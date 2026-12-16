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

#include <algorithm>
#include <cstdlib>
#include <curl/curl.h>
#include <map>

static const long S3_CONNECT_TIMEOUT_SECONDS = 10;
static const long S3_REQUEST_TIMEOUT_SECONDS = 120;
static const char *S3_DEFAULT_FILTER = "\\.json$";

/* A scan asks for the same directory once per layer; within one process the bucket is listed once. */
static std::map<std::string, std::vector<std::string>> listedDirectories;

static std::string getEnvironment(const char *name) {
  const char *value = getenv(name);
  return value == nullptr ? "" : value;
}

/* Splits a location in the part before the # and the fragment, which includes the #. */
static void splitFragment(const std::string &location, std::string &url, std::string &fragment) {
  const auto hash = location.find('#');
  url = location.substr(0, hash);
  fragment = hash == std::string::npos ? "" : location.substr(hash);
}

/* The value of a parameter in a fragment like #mode=kerchunk,s3&aws.region=eu-west-1 */
static std::string getFragmentParameter(const std::string &fragment, const std::string &name) {
  if (fragment.size() < 2) return "";
  for (const auto &parameter: CT::split(fragment.substr(1), "&")) {
    if (CT::startsWith(parameter, name + "=")) return parameter.substr(name.size() + 1);
  }
  return "";
}

static bool fragmentHasS3Mode(const std::string &fragment) {
  for (const auto &mode: CT::split(getFragmentParameter(fragment, "mode"), ",")) {
    if (mode == "s3") return true;
  }
  return false;
}

static std::string getS3Region(const std::string &fragment) {
  std::string region = getFragmentParameter(fragment, "aws.region");
  if (region.empty()) region = getEnvironment("AWS_REGION");
  if (region.empty()) region = getEnvironment("AWS_DEFAULT_REGION");
  if (region.empty()) region = "us-east-1";
  return region;
}

bool parseS3ObjectDirectory(const std::string &location, S3ObjectDirectory &directory) {
  std::string url;
  splitFragment(location, url, directory.fragment);
  const std::string scheme = CT::startsWith(url, "https://") ? "https://" : CT::startsWith(url, "http://") ? "http://" : "";
  if (scheme.empty() || !CT::endsWith(url, "/") || !fragmentHasS3Mode(directory.fragment)) {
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
  std::string url, fragment;
  splitFragment(objectLocation, url, fragment);
  return url.substr(url.find_last_of('/') + 1);
}

bool isS3ObjectInDirectory(const std::string &objectLocation, const std::string &directoryLocation, const std::string &filter) {
  S3ObjectDirectory directory;
  if (!parseS3ObjectDirectory(directoryLocation, directory)) {
    return false;
  }
  std::string objectUrl, objectFragment;
  splitFragment(objectLocation, objectUrl, objectFragment);
  const std::string directoryUrl = directory.endpoint + "/" + directory.bucket + "/" + directory.prefix;
  if (objectFragment != directory.fragment || !CT::startsWith(objectUrl, directoryUrl) || objectUrl.size() == directoryUrl.size() || CT::endsWith(objectUrl, "/")) {
    return false;
  }
  return CT::testRegEx(getS3ObjectName(objectLocation), filter.empty() ? S3_DEFAULT_FILTER : filter.c_str());
}

static std::string decodeXMLEntities(std::string text) {
  static const std::pair<const char *, const char *> entities[] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
  for (const auto &entity: entities) {
    text = CT::replace(text, entity.first, entity.second);
  }
  return text;
}

/* Returns the text of the first <tag>...</tag> at or after position from, and moves from behind it. Returns false if there is none. */
static bool nextElementText(const std::string &xml, const std::string &tag, size_t &from, std::string &text) {
  const std::string open = "<" + tag + ">", close = "</" + tag + ">";
  const auto start = xml.find(open, from);
  if (start == std::string::npos) return false;
  const auto end = xml.find(close, start + open.size());
  if (end == std::string::npos) return false;
  text = xml.substr(start + open.size(), end - start - open.size());
  from = end + close.size();
  return true;
}

S3ObjectListPage parseS3ObjectListPage(const std::string &xml) {
  S3ObjectListPage page;
  size_t position = 0;
  std::string contents;
  while (nextElementText(xml, "Contents", position, contents)) {
    S3Object object;
    size_t keyPosition = 0, datePosition = 0;
    std::string key, lastModified;
    if (!nextElementText(contents, "Key", keyPosition, key)) continue;
    object.key = decodeXMLEntities(key);
    // 2024-06-01T12:34:56.789Z, kept in seconds like the dates of files on disk
    if (nextElementText(contents, "LastModified", datePosition, lastModified) && lastModified.size() >= 19) object.lastModified = lastModified.substr(0, 19) + "Z";
    page.objects.push_back(object);
  }
  position = 0;
  std::string truncated, token;
  if (nextElementText(xml, "IsTruncated", position, truncated) && truncated == "true") {
    position = 0;
    if (nextElementText(xml, "NextContinuationToken", position, token)) {
      page.nextContinuationToken = decodeXMLEntities(token);
    }
  }
  return page;
}

static size_t appendToString(char *data, size_t size, size_t count, void *destination) {
  static_cast<std::string *>(destination)->append(data, size * count);
  return size * count;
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
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendToString);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
  const CURLcode result = curl_easy_perform(curl);
  long httpStatus = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, nullptr);
  if (result != CURLE_OK) {
    CDBError("Unable to list S3 bucket [%s] at [%s]: %s", directory.bucket.c_str(), directory.endpoint.c_str(), errorBuffer[0] != 0 ? errorBuffer : curl_easy_strerror(result));
    throw(__LINE__);
  }
  if (httpStatus != 200) {
    CDBError("Unable to list S3 bucket [%s] at [%s]: HTTP status %ld: %s", directory.bucket.c_str(), directory.endpoint.c_str(), httpStatus, body.substr(0, 300).c_str());
    throw(__LINE__);
  }
  return body;
}

/* A curl handle that signs its requests with the credentials in the environment, for the region of the location */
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

    const std::string accessKey = getEnvironment("AWS_ACCESS_KEY_ID"), secretKey = getEnvironment("AWS_SECRET_ACCESS_KEY");
    if (!accessKey.empty() && !secretKey.empty()) {
      // libcurl copies these strings
      curl_easy_setopt(curl, CURLOPT_AWS_SIGV4, ("aws:amz:" + getS3Region(fragment) + ":s3").c_str());
      curl_easy_setopt(curl, CURLOPT_USERPWD, (accessKey + ":" + secretKey).c_str());
      // Temporary credentials are only accepted with their session token. libcurl does not copy the list of headers.
      const std::string sessionToken = getEnvironment("AWS_SESSION_TOKEN");
      if (!sessionToken.empty()) {
        headers = curl_slist_append(headers, ("x-amz-security-token: " + sessionToken).c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      }
    }
  }
  ~S3ListCurl() {
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
  }
  S3ListCurl(const S3ListCurl &) = delete;
  S3ListCurl &operator=(const S3ListCurl &) = delete;
};

/* The key of an object as the path of its URL */
static std::string encodeKey(const std::string &key) {
  static const char *hex = "0123456789ABCDEF";
  std::string result;
  for (const unsigned char c: key) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
      result += (char)c;
    } else {
      result += '%';
      result += hex[c >> 4];
      result += hex[c & 15];
    }
  }
  return result;
}

std::vector<std::string> listS3Objects(const std::string &location, const std::string &filter, const std::string &subDirectory) {
  S3ObjectDirectory directory;
  if (!parseS3ObjectDirectory(location, directory)) {
    CDBError("[%s] is not a S3 directory, expected http(s)://<host>/<bucket>/[<prefix>/]#mode=kerchunk,s3", location.c_str());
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
      const std::string objectLocation = directory.endpoint + "/" + directory.bucket + "/" + encodeKey(object.key) + directory.fragment;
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
