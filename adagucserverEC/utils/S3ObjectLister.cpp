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

#include "S3ObjectLister.h"
#include "CDebugger.h"
#include "CDirReader.h"
#include "CTString.h"
#include "objectstore/ObjectStoreUtils.h"
#include "objectstore/S3Credentials.h"

#include <algorithm>
#include <cstdlib>
#include <curl/curl.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <map>

static const long S3_CONNECT_TIMEOUT_SECONDS = 10;
static const long S3_REQUEST_TIMEOUT_SECONDS = 120;
static const char *S3_DEFAULT_FILTER = "\\.json$";

/* A scan asks for the same directory once per layer; within one process the bucket is listed once. */
static std::map<std::string, std::vector<std::string>> listedDirectories;

bool parseS3ObjectDirectory(const std::string &location, S3ObjectDirectory &directory) {
  const ObjectStore::Location parsed = ObjectStore::parseLocation(location);
  const std::string &url = parsed.url;
  directory.fragment = parsed.fragment;
  const std::string scheme = CT::startsWith(url, "https://") ? "https://" : CT::startsWith(url, "http://") ? "http://" : "";
  if (scheme.empty() || !CT::endsWith(url, "/") || !parsed.hasMode("s3")) {
    return false;
  }
  const auto bucketStart = url.find('/', scheme.size());
  if (bucketStart == std::string::npos || bucketStart == scheme.size()) {
    return false;
  }
  const auto bucketEnd = url.find('/', bucketStart + 1);
  if (bucketEnd == std::string::npos || bucketEnd == bucketStart + 1) {
    return false;
  }
  directory.endpoint = url.substr(0, bucketStart);
  directory.bucket = url.substr(bucketStart + 1, bucketEnd - bucketStart - 1);
  directory.prefix = url.substr(bucketEnd + 1);
  return true;
}

bool isS3ObjectDirectory(const std::string &location) {
  S3ObjectDirectory directory;
  return parseS3ObjectDirectory(location, directory);
}

std::string getS3ObjectName(const std::string &objectLocation) {
  const std::string url = ObjectStore::parseLocation(objectLocation).url;
  return url.substr(url.find_last_of('/') + 1);
}

bool isS3ObjectInDirectory(const std::string &objectLocation, const std::string &directoryLocation, const std::string &filter) {
  S3ObjectDirectory directory;
  if (!parseS3ObjectDirectory(directoryLocation, directory)) {
    return false;
  }
  const ObjectStore::Location object = ObjectStore::parseLocation(objectLocation);
  const std::string &objectUrl = object.url, &objectFragment = object.fragment;
  const std::string directoryUrl = directory.endpoint + "/" + directory.bucket + "/" + directory.prefix;
  if (objectFragment != directory.fragment || !CT::startsWith(objectUrl, directoryUrl) || objectUrl.size() == directoryUrl.size() || CT::endsWith(objectUrl, "/")) {
    return false;
  }
  return CT::testRegEx(getS3ObjectName(objectLocation), filter.empty() ? S3_DEFAULT_FILTER : filter.c_str());
}

/* The text of an element, with entities resolved */
static std::string getElementText(xmlNode *element) {
  xmlChar *content = xmlNodeGetContent(element);
  std::string text = content == nullptr ? "" : (const char *)content;
  xmlFree(content);
  return text;
}

static bool isElement(xmlNode *node, const char *name) { return node->type == XML_ELEMENT_NODE && xmlStrcmp(node->name, (const xmlChar *)name) == 0; }

S3ObjectListPage parseS3ObjectListPage(const std::string &xml) {
  S3ObjectListPage page;
  // Not over the network, and without expanding entities that the document defines itself
  xmlDoc *document = xmlReadMemory(xml.data(), (int)xml.size(), "ListObjectsV2.xml", nullptr, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  xmlNode *root = document == nullptr ? nullptr : xmlDocGetRootElement(document);
  if (root == nullptr || !isElement(root, "ListBucketResult")) {
    if (document != nullptr) xmlFreeDoc(document);
    CDBError("The response of the S3 bucket is not a list of objects");
    throw(__LINE__);
  }
  bool isTruncated = false;
  std::string nextContinuationToken;
  for (xmlNode *node = root->children; node != nullptr; node = node->next) {
    if (isElement(node, "IsTruncated")) {
      isTruncated = getElementText(node) == "true";
    } else if (isElement(node, "NextContinuationToken")) {
      nextContinuationToken = getElementText(node);
    } else if (isElement(node, "Contents")) {
      S3Object object;
      for (xmlNode *field = node->children; field != nullptr; field = field->next) {
        if (isElement(field, "Key")) {
          object.key = getElementText(field);
        } else if (isElement(field, "LastModified")) {
          // 2024-06-01T12:34:56.789Z, kept in seconds like the dates of files on disk
          const std::string lastModified = getElementText(field);
          if (lastModified.size() >= 19) object.lastModified = lastModified.substr(0, 19) + "Z";
        }
      }
      if (!object.key.empty()) page.objects.push_back(object);
    }
  }
  xmlFreeDoc(document);
  if (isTruncated) page.nextContinuationToken = nextContinuationToken;
  return page;
}

/* Does one ListObjectsV2 request for all keys that start with prefix, and returns the body. Throws int on failure. */
static std::string requestS3ObjectListPage(CURL *curl, const S3ObjectDirectory &directory, const std::string &prefix, const std::string &continuationToken) {
  auto encode = [curl](const std::string &value) {
    char *escaped = curl_easy_escape(curl, value.c_str(), (int)value.size());
    std::string result = escaped == nullptr ? "" : escaped;
    curl_free(escaped);
    return result;
  };
  // The query parameters are in alphabetical order, as the request signature requires.
  std::string url = directory.endpoint + "/" + directory.bucket + "?";
  if (!continuationToken.empty()) {
    url += "continuation-token=" + encode(continuationToken) + "&";
  }
  url += "list-type=2&max-keys=1000&prefix=" + encode(prefix);

  std::string body;
  char errorBuffer[CURL_ERROR_SIZE] = "";
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ObjectStore::appendToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
  const CURLcode result = curl_easy_perform(curl);
  long httpStatus = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, nullptr);
  // A layer is also scanned by the request that first asks for it, so the bucket and what it answers go to the log only
  if (result != CURLE_OK) {
    ObjectStore::logReadFailure(url, std::string("unable to list the S3 bucket: ") + curl_easy_strerror(result), errorBuffer);
    throw(__LINE__);
  }
  if (httpStatus != 200) {
    ObjectStore::logReadFailure(url, "unable to list the S3 bucket: HTTP status " + std::to_string(httpStatus), body);
    throw(__LINE__);
  }
  return body;
}

/* A curl handle that signs its requests for the region of the location, when there are credentials (see ObjectStore::getS3Credentials) */
struct S3ListCurl {
  CURL *curl = nullptr;
  curl_slist *headers = nullptr;

  explicit S3ListCurl(const std::string &fragment) {
    curl = curl_easy_init();
    if (curl == nullptr) {
      CDBError("Unable to initialize curl");
      throw(__LINE__);
    }
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, S3_CONNECT_TIMEOUT_SECONDS);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, S3_REQUEST_TIMEOUT_SECONDS);

    const ObjectStore::S3Credentials credentials = ObjectStore::getS3Credentials();
    if (credentials.isSet()) {
      ObjectStore::signForS3(curl, ObjectStore::getS3Region(ObjectStore::parseLocation(fragment)), credentials, headers);
    }
  }
  ~S3ListCurl() {
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
  }
  S3ListCurl(const S3ListCurl &) = delete;
  S3ListCurl &operator=(const S3ListCurl &) = delete;
};

std::vector<std::string> listS3Objects(const std::string &location, const std::string &filter, const std::string &subDirectory) {
  S3ObjectDirectory directory;
  if (!parseS3ObjectDirectory(location, directory)) {
    CDBError("[%s] is not a S3 directory, expected http(s)://<host>/<bucket>/[<prefix>/]#mode=s3 (with the mode of the objects, like #mode=kerchunk,s3)", location.c_str());
    throw(__LINE__);
  }
  std::string prefix = directory.prefix;
  if (!subDirectory.empty()) {
    prefix += subDirectory;
    if (!CT::endsWith(prefix, "/")) prefix += "/";
  }
  const std::string nameFilter = filter.empty() ? S3_DEFAULT_FILTER : filter;

  const std::string cacheKey = location + "\n" + nameFilter + "\n" + prefix;
  const auto cached = listedDirectories.find(cacheKey);
  if (cached != listedDirectories.end()) {
    return cached->second;
  }

  // Released when this function returns, also when a request fails
  S3ListCurl s3(directory.fragment);

  std::vector<std::string> objects;
  size_t numberOfRequests = 0;
  std::string continuationToken;
  do {
    const S3ObjectListPage page = parseS3ObjectListPage(requestS3ObjectListPage(s3.curl, directory, prefix, continuationToken));
    numberOfRequests++;
    for (const auto &object: page.objects) {
      // Not the markers that some tools write for directories, and not hidden objects
      const std::string name = object.key.substr(object.key.find_last_of('/') + 1);
      if (name.empty() || name[0] == '.' || !CT::startsWith(object.key, prefix)) continue;
      if (!CT::testRegEx(name, nameFilter.c_str())) continue;
      const std::string objectLocation = directory.endpoint + "/" + directory.bucket + "/" + ObjectStore::percentEncodePath(object.key) + directory.fragment;
      if (!object.lastModified.empty()) setFileDate(objectLocation, object.lastModified);
      objects.push_back(objectLocation);
    }
    continuationToken = page.nextContinuationToken;
  } while (!continuationToken.empty());

  std::sort(objects.begin(), objects.end());
  CDBDebug("Listed S3 directory [%s]: %lu objects match filter [%s], in %lu requests", location.c_str(), objects.size(), nameFilter.c_str(), numberOfRequests);
  listedDirectories[cacheKey] = objects;
  return objects;
}
