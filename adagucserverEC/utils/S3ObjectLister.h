/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  Lists the objects in an S3 bucket, like files in a directory
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-14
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

#ifndef S3OBJECTLISTER_H
#define S3OBJECTLISTER_H

#include <string>
#include <vector>

/**
 * A directory of kerchunk reference files on S3 is written like the URL of a single reference file, but ending in a slash:
 *
 *   single file: https://<host>[:<port>]/<bucket>/[<prefix>/]<name>.json#mode=kerchunk,s3
 *   directory:   https://<host>[:<port>]/<bucket>/[<prefix>/]#mode=kerchunk,s3
 *
 * Both can also be http, for an endpoint without TLS. The fragment can also give the region that requests are signed for,
 * like #mode=kerchunk,s3&aws.region=eu-west-1
 *
 * Listing a directory gives the URLs of the objects below it, each with the fragment of the directory. These are what the
 * reader opens and what is kept as "file" in the database.
 */
struct S3ObjectDirectory {
  std::string endpoint; // https://<host>[:<port>], or http://
  std::string bucket;
  std::string prefix;   // Empty, or ending in a slash
  std::string fragment; // Including the #, for example #mode=kerchunk,s3
};

/** An object in a ListObjectsV2 response */
struct S3Object {
  std::string key;
  std::string lastModified; // As YYYY-MM-DDThh:mm:ssZ
};

/** One page of an S3 ListObjectsV2 response */
struct S3ObjectListPage {
  std::vector<S3Object> objects;
  std::string nextContinuationToken; // Set when there are more pages
};

/** True when the location is an https or http URL with "s3" in its mode, of which the path ends in a slash. */
bool isS3ObjectDirectory(const std::string &location);

/** Splits the location of a directory into its parts. Returns false if it is not a S3 directory. */
bool parseS3ObjectDirectory(const std::string &location, S3ObjectDirectory &directory);

/** Extracts the objects and the continuation token from the XML of a ListObjectsV2 response. */
S3ObjectListPage parseS3ObjectListPage(const std::string &xml);

/**
 * The name of an object as the FilePath filter sees it: the last part of the path, without the fragment.
 * For https://host/bucket/a/b.json#mode=kerchunk,s3 that is b.json.
 */
std::string getS3ObjectName(const std::string &objectLocation);

/** True when the object lies in the directory, at any depth, and its name matches the filter. */
bool isS3ObjectInDirectory(const std::string &objectLocation, const std::string &directoryLocation, const std::string &filter);

/**
 * Lists the objects in a S3 directory, including those in subdirectories.
 *
 * Credentials come from AWS_ACCESS_KEY_ID and AWS_SECRET_ACCESS_KEY, and AWS_SESSION_TOKEN for temporary credentials; the
 * region from aws.region= in the fragment of the location, or from AWS_REGION or AWS_DEFAULT_REGION, else us-east-1. These are
 * the same as the reader uses to open the objects. Without credentials the request is not signed, which works for public
 * buckets.
 *
 * The modification date of every listed object is made known with setFileDate, so that an object that was written again is
 * scanned again.
 *
 * @param location The directory, see S3ObjectDirectory
 * @param filter POSIX regexp that the name of an object must match, for example ^.*\.kerchunk\.json$. Empty: names ending in .json
 * @param subDirectory Optional: only list this subdirectory of the location
 * @returns The sorted locations of the objects, each with the fragment of the directory
 * @throws int when the bucket cannot be listed
 */
std::vector<std::string> listS3Objects(const std::string &location, const std::string &filter, const std::string &subDirectory = "");

#endif
