/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  What reading from HTTP(S) and S3 shares: locations, S3 region and signing, small helpers
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-16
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

#include "ObjectStoreUtils.h"
#include "CDebugger.h"
#include "CTString.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace ObjectStore {

  std::string getEnvironment(const char *name) {
    const char *value = getenv(name);
    return value == nullptr ? "" : value;
  }

  bool isHttpUrl(const std::string &url) { return CT::startsWith(url, "http://") || CT::startsWith(url, "https://"); }

  std::string percentEncodePath(const std::string &path) {
    static const char *hex = "0123456789ABCDEF";
    std::string result;
    for (const unsigned char c: path) {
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

  bool Location::hasMode(const char *mode) const { return std::find(modes.begin(), modes.end(), mode) != modes.end(); }

  Location parseLocation(const std::string &location) {
    Location result;
    const auto hash = location.find('#');
    result.url = location.substr(0, hash);
    if (hash == std::string::npos) return result;
    result.hasFragment = true;
    result.fragment = location.substr(hash);
    for (const auto &parameter: CT::split(location.substr(hash + 1), "&")) {
      const auto equals = parameter.find('=');
      const std::string key = parameter.substr(0, equals);
      const std::string value = equals == std::string::npos ? "" : parameter.substr(equals + 1);
      result.parameters[key] = value;
      if (key == "mode") {
        for (const auto &mode: CT::split(value, ",")) result.modes.push_back(mode);
      }
    }
    return result;
  }

  std::string getS3Region(const Location &location) {
    const auto found = location.parameters.find("aws.region");
    std::string region = found == location.parameters.end() ? "" : found->second;
    if (region.empty()) region = getEnvironment("AWS_REGION");
    if (region.empty()) region = getEnvironment("AWS_DEFAULT_REGION");
    if (region.empty()) region = "us-east-1";
    return region;
  }

  size_t appendToString(char *data, size_t size, size_t count, void *destination) {
    static_cast<std::string *>(destination)->append(data, size * count);
    return size * count;
  }

  void signForS3(CURL *curl, const std::string &region, const S3Credentials &credentials, struct curl_slist *&headers) {
    // libcurl copies these strings
    curl_easy_setopt(curl, CURLOPT_AWS_SIGV4, ("aws:amz:" + region + ":s3").c_str());
    curl_easy_setopt(curl, CURLOPT_USERPWD, (credentials.accessKeyId + ":" + credentials.secretAccessKey).c_str());
    if (!credentials.sessionToken.empty()) {
      headers = curl_slist_append(headers, ("x-amz-security-token: " + credentials.sessionToken).c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
  }

  void logReadFailure(const std::string &location, const std::string &problem, const std::string &detail) {
    // Without line ends, so that a response is one line in the log
    std::string text = detail.substr(0, 300);
    std::replace_if(text.begin(), text.end(), [](unsigned char c) { return c < 32; }, ' ');
    CDBWarning("Reading [%s] failed: %s%s%s", location.c_str(), problem.c_str(), text.empty() ? "" : ": ", text.c_str());
    CDBError("Unable to read from the object store: %s", problem.c_str());
  }

} // namespace ObjectStore
