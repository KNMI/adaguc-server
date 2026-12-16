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

#ifndef OBJECTSTOREUTILS_H
#define OBJECTSTOREUTILS_H

#include "S3Credentials.h"

#include <curl/curl.h>
#include <map>
#include <string>
#include <vector>

namespace ObjectStore {

  /** The value of an environment variable, or empty when it is not set */
  std::string getEnvironment(const char *name);

  /** True for http:// and https:// */
  bool isHttpUrl(const std::string &url);

  /** Percent-encodes everything except the unreserved characters and the slash, like the key of an object as the path of its URL */
  std::string percentEncodePath(const std::string &path);

  /** A location split in the part before the # and the parameters of the fragment, like #mode=kerchunk,s3&aws.region=eu-west-1 */
  struct Location {
    std::string url;
    std::string fragment; // Including the #; empty when there is none
    bool hasFragment = false;
    std::map<std::string, std::string> parameters;
    std::vector<std::string> modes;
    bool hasMode(const char *mode) const;
  };

  Location parseLocation(const std::string &location);

  /**
   * The region that requests to S3 are signed for: aws.region= in the fragment of the location, else AWS_REGION, else
   * AWS_DEFAULT_REGION, else us-east-1
   */
  std::string getS3Region(const Location &location);

  /** For CURLOPT_WRITEFUNCTION: appends what was received to the std::string given as CURLOPT_WRITEDATA */
  size_t appendToString(char *data, size_t size, size_t count, void *destination);

  /**
   * Makes curl sign its requests for S3 in this region (AWS Signature Version 4). Temporary credentials are only accepted
   * with their session token: that header is added to headers, which the caller frees with curl_slist_free_all after the
   * handle is cleaned up, because libcurl does not copy the list.
   */
  void signForS3(CURL *curl, const std::string &region, const S3Credentials &credentials, struct curl_slist *&headers);

  /**
   * Logs why reading failed. The log gets the location and the detail, like the start of a response; the error, which adaguc-server also
   * shows to who did the request, only says what went wrong: URLs of buckets and what a server answers are not for them.
   */
  void logReadFailure(const std::string &location, const std::string &problem, const std::string &detail = "");

} // namespace ObjectStore

#endif
