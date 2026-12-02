/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  Lists the Zarr stores in an S3 bucket, like files in a directory
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-11-19
 *
 ******************************************************************************
 *
 * Copyright 2026, Royal Netherlands Meteorological Institute (KNMI)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ******************************************************************************/

#ifndef S3LISTER_H
#define S3LISTER_H

#include <string>
#include <vector>

/**
 * A directory of Zarr stores on S3 is written like the URL of a single store, but ending in a slash. The fragment is the
 * notation of the NetCDF library, which the Zarr reader of adaguc-server takes as well:
 *
 *   single store: https://<host>[:<port>]/<bucket>/[<prefix>/]<name>.zarr#mode=zarr,s3
 *   directory:    https://<host>[:<port>]/<bucket>/[<prefix>/]#mode=zarr,s3
 *
 * Both can also be http, for an endpoint without TLS.
 *
 * Listing a directory gives the URLs of the stores below it. These are what the Zarr reader opens (or the NetCDF library,
 * for a layer with <DataReader>NetCDF</DataReader>), and what is kept as "file" in the database.
 */
struct S3Directory {
  std::string endpoint; // https://<host>[:<port>], or http://
  std::string bucket;
  std::string prefix;   // Empty, or ending in a slash
  std::string fragment; // Including the #, for example #mode=zarr,s3
};

/** One page of an S3 ListObjectsV2 response that was requested with a delimiter. */
struct S3ListPage {
  std::vector<std::string> prefixes; // The "subdirectories": keys up to and including the next slash
  std::vector<std::string> keys;     // The objects directly below the prefix that was listed
  std::string nextContinuationToken; // Set when there are more pages
};

/** True when the location is an https or http URL with "s3" in its mode, of which the path ends in a slash. */
bool isS3Directory(const std::string &location);

/**
 * The region that requests for a directory or store are signed for: aws.region= in its fragment, like
 * #mode=zarr,s3&aws.region=eu-west-1, otherwise AWS_REGION, AWS_DEFAULT_REGION or us-east-1. The same as the Zarr reader
 * uses to open the stores.
 *
 * @param fragment The fragment of the location, including the #
 */
std::string getS3Region(const std::string &fragment);

/** Splits the location of a directory into its parts. Returns false if it is not a S3 directory. */
bool parseS3Directory(const std::string &location, S3Directory &directory);

/** Extracts the prefixes, the keys of the objects and the continuation token from the XML of a ListObjectsV2 response. */
S3ListPage parseS3ListPage(const std::string &xml);

/**
 * The name of a store as the FilePath filter sees it: the last part of the path, without the fragment.
 * For https://host/bucket/a/b.zarr#mode=zarr,s3 that is b.zarr.
 */
std::string getS3StoreName(const std::string &storeLocation);

/** True when the store lies in the directory, at any depth, and its name matches the filter. */
bool isS3StoreInDirectory(const std::string &storeLocation, const std::string &directoryLocation, const std::string &filter);

/**
 * True when the store at the given location (a single store, as listed by listS3Stores) is complete: it has consolidated
 * metadata. Writers write that last, so a store that is still being written is not complete. For Zarr v2 that is the key
 * .zmetadata, for Zarr v3 it is in the zarr.json of the root group, see hasConsolidatedMetadataV3.
 * Costs one request per Zarr v2 store and two per Zarr v3 store, so it is meant for stores that are new to the index only.
 */
bool isS3StoreComplete(const std::string &storeLocation);

/** True when the text of the zarr.json of the root group of a Zarr v3 store holds consolidated metadata, as zarr-python writes it */
bool hasConsolidatedMetadataV3(const std::string &zarrJson);

/**
 * Lists the Zarr stores in a S3 directory, including those in subdirectories.
 *
 * A store is a key prefix ending in ".zarr/". Stores are not descended into.
 * Credentials come from AWS_ACCESS_KEY_ID and AWS_SECRET_ACCESS_KEY, and AWS_SESSION_TOKEN for temporary credentials;
 * the region from the fragment of the location or from AWS_REGION, see getS3Region. These are the same as the Zarr reader
 * uses to open the stores. Without credentials the request is not signed.
 *
 * @param location The directory, see S3Directory
 * @param filter POSIX regexp that the name of a store must match, for example ^radar_.*\.zarr$. Empty matches all stores.
 * @param subDirectory Optional: only list this subdirectory of the location
 * @returns The sorted locations of the stores, each with the fragment of the directory
 * @throws int when the bucket cannot be listed
 */
std::vector<std::string> listS3Stores(const std::string &location, const std::string &filter, const std::string &subDirectory = "");

/** What lies directly below a S3 directory, by name and sorted: the Zarr stores, the other "subdirectories" and the objects */
struct S3DirectoryListing {
  std::vector<std::string> directories;
  std::vector<std::string> stores;
  std::vector<std::string> files;
};

/**
 * Lists one level of a S3 directory, to browse it like a directory on disk. Names starting with a dot are left out.
 * Signed like listS3Stores.
 *
 * @param location The directory, see S3Directory
 * @param subDirectory Optional: the subdirectory of the location to list, relative to it
 * @throws int when the bucket cannot be listed
 */
S3DirectoryListing listS3Directory(const std::string &location, const std::string &subDirectory = "");

/**
 * The location of the store at a path below a directory: for the directory https://host/bucket/a/#mode=zarr,s3 and the
 * path b/c.zarr that is https://host/bucket/a/b/c.zarr#mode=zarr,s3.
 *
 * @param directoryLocation The directory, see S3Directory
 * @param storePath The path of the store, relative to the directory
 * @returns The location, or an empty string when the directory is not a S3 directory, or the path is not that of a store
 * below the directory: it has to end in .zarr and cannot have empty parts, or parts starting with a dot.
 */
std::string getS3StoreLocation(const std::string &directoryLocation, const std::string &storePath);

/**
 * Reads an object that lies directly in a S3 directory, like a file in a directory on disk. Signed like listS3Stores.
 *
 * @param directoryLocation The directory, see S3Directory. For a directory without Zarr stores the mode can be just s3:
 * https://host/bucket/config/#mode=s3
 * @param name The name of the object in the directory, without slashes
 * @param body Is set to the content of the object
 * @returns The HTTP status: 200 when the object is read, 404 when it is not there. 0 when the request failed, the directory
 * is not a S3 directory or the name is not a name in the directory; that is logged as a warning.
 */
long readS3File(const std::string &directoryLocation, const std::string &name, std::string &body);

/**
 * Splits the location of a file on S3 in its directory and its name, for readS3File. A file is written like a directory,
 * without the slash at the end: https://host/bucket/config/includes/styles.xml#mode=s3
 *
 * @returns False when the location is not that of a file on S3
 */
bool parseS3FileLocation(const std::string &location, std::string &directoryLocation, std::string &name);

#endif
