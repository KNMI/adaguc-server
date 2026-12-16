/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  The AWS credentials that requests to S3 are signed with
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

#include "AwsCredentials.h"
#include "CDebugger.h"
#include "CTString.h"
#include "json.hpp"

#include <cstdio>
#include <cstdlib>
#include <curl/curl.h>
#include <fstream>
#include <mutex>
#include <sstream>

/*
 * The credentials come from a chain of providers, tried in order, as in botocore (botocore/credentials.py), the library
 * that boto3 uses. Each provider has the METHOD name that botocore gives it:
 *
 *   env             AWS_ACCESS_KEY_ID, AWS_SECRET_ACCESS_KEY and AWS_SESSION_TOKEN. Not AWS specific: S3 that is not
 *                   at AWS (MinIO, Ceph) takes its credentials from these variables too.
 *   container-role  AWS specific: the role of an ECS or Fargate task, or of an EKS pod with Pod Identity, from the
 *                   container credentials endpoint. Only used when AWS has set AWS_CONTAINER_CREDENTIALS_RELATIVE_URI
 *                   or AWS_CONTAINER_CREDENTIALS_FULL_URI.
 *
 * Not supported from the chain of botocore: the shared credentials and config files (~/.aws), assume-role, web
 * identity (EKS with IRSA), SSO, credential processes and the instance metadata of EC2 (iam-role).
 */

namespace Kerchunk {

  // The host of the credentials endpoint of ECS, for AWS_CONTAINER_CREDENTIALS_RELATIVE_URI
  static const char *ECS_CREDENTIALS_HOST = "http://169.254.170.2";
  static const long CREDENTIALS_CONNECT_TIMEOUT_SECONDS = 2;
  static const long CREDENTIALS_REQUEST_TIMEOUT_SECONDS = 5;
  // The refresh windows of botocore. From 15 minutes before temporary credentials expire new ones are fetched; when
  // that fails, the ones there are keep being used until 10 minutes before they expire, so that a request is never
  // signed with credentials that expire while it runs.
  static const time_t ADVISORY_REFRESH_SECONDS = 15 * 60;
  static const time_t MANDATORY_REFRESH_SECONDS = 10 * 60;
  // After a failure the endpoint is not asked again for this long, so that every read does not wait for a timeout
  static const time_t RETRY_AFTER_FAILURE_SECONDS = 60;

  static std::string getEnvironment(const char *name) {
    const char *value = getenv(name);
    return value == nullptr ? "" : value;
  }

  bool parseContainerCredentials(const std::string &body, AwsCredentials &credentials, time_t &expiration, std::string &error) {
    nlohmann::json json = nlohmann::json::parse(body, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
      error = "the response is not a JSON object";
      return false;
    }
    for (const char *field: {"AccessKeyId", "SecretAccessKey", "Token", "Expiration"}) {
      if (!json.contains(field) || !json[field].is_string() || json[field].get<std::string>().empty()) {
        error = std::string("the response has no ") + field;
        return false;
      }
    }
    const std::string expirationText = json["Expiration"].get<std::string>();
    struct tm time = {};
    int consumed = 0;
    if (sscanf(expirationText.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &time.tm_year, &time.tm_mon, &time.tm_mday, &time.tm_hour, &time.tm_min, &time.tm_sec, &consumed) != 6 ||
        consumed < 19) {
      error = "the expiration [" + expirationText + "] is not a time";
      return false;
    }
    // Fractions of seconds and the time zone are ignored: the endpoints give the time in UTC
    time.tm_year -= 1900;
    time.tm_mon -= 1;
    expiration = timegm(&time);
    credentials.accessKeyId = json["AccessKeyId"].get<std::string>();
    credentials.secretAccessKey = json["SecretAccessKey"].get<std::string>();
    credentials.sessionToken = json["Token"].get<std::string>();
    return true;
  }

  bool isAllowedContainerCredentialsUrl(const std::string &url) {
    if (CT::startsWith(url, "https://")) return true;
    if (!CT::startsWith(url, "http://")) return false;
    std::string host = url.substr(7);
    host = host.substr(0, host.find_first_of("/?#"));
    if (host.find('@') != std::string::npos) return false; // No user information
    // Without the port; an IPv6 address is between brackets
    if (CT::startsWith(host, "[")) {
      host = host.substr(0, host.find(']') + 1);
    } else {
      host = host.substr(0, host.find(':'));
    }
    return CT::startsWith(host, "127.") || host == "localhost" || host == "[::1]" || host == "169.254.170.2" || host == "169.254.170.23" || host == "[fd00:ec2::23]";
  }

  static size_t appendToString(char *data, size_t size, size_t count, void *destination) {
    static_cast<std::string *>(destination)->append(data, size * count);
    return size * count;
  }

  /* The value of the Authorization header for the endpoint, or empty */
  static std::string getAuthorizationToken() {
    const std::string tokenFile = getEnvironment("AWS_CONTAINER_AUTHORIZATION_TOKEN_FILE");
    if (!tokenFile.empty()) {
      std::ifstream file(tokenFile);
      std::stringstream content;
      content << file.rdbuf();
      std::string token = content.str();
      while (!token.empty() && (token.back() == '\n' || token.back() == '\r')) token.pop_back();
      if (!token.empty()) return token;
      CDBWarning("Unable to read the container authorization token from [%s]", tokenFile.c_str());
    }
    return getEnvironment("AWS_CONTAINER_AUTHORIZATION_TOKEN");
  }

  /* Fetches the credentials from the endpoint. Returns false with the problem logged. */
  static bool fetchContainerCredentials(const std::string &url, AwsCredentials &credentials, time_t &expiration) {
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
      CDBError("Unable to initialize curl to fetch the container credentials");
      return false;
    }
    std::string body;
    char errorBuffer[CURL_ERROR_SIZE] = "";
    struct curl_slist *headers = nullptr;
    const std::string token = getAuthorizationToken();
    if (!token.empty()) headers = curl_slist_append(headers, ("Authorization: " + token).c_str());
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, CREDENTIALS_CONNECT_TIMEOUT_SECONDS);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, CREDENTIALS_REQUEST_TIMEOUT_SECONDS);
    // The endpoint is local: never through a proxy from HTTP_PROXY, and no redirects that could take the token elsewhere
    curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendToString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
    if (headers != nullptr) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    const CURLcode result = curl_easy_perform(curl);
    long httpStatus = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);

    // The URL is not logged: the relative URI of ECS identifies the credentials of the task
    if (result != CURLE_OK) {
      CDBError("Unable to fetch the container credentials: %s", errorBuffer[0] != 0 ? errorBuffer : curl_easy_strerror(result));
      return false;
    }
    if (httpStatus != 200) {
      CDBError("Unable to fetch the container credentials: HTTP status %ld", httpStatus);
      return false;
    }
    std::string error;
    if (!parseContainerCredentials(body, credentials, expiration, error)) {
      CDBError("Unable to fetch the container credentials: %s", error.c_str());
      return false;
    }
    return true;
  }

  /* The URL of the container credentials endpoint, or empty when there is none */
  static std::string getContainerCredentialsUrl() {
    const std::string relativeUri = getEnvironment("AWS_CONTAINER_CREDENTIALS_RELATIVE_URI");
    if (!relativeUri.empty()) return ECS_CREDENTIALS_HOST + relativeUri;
    const std::string fullUri = getEnvironment("AWS_CONTAINER_CREDENTIALS_FULL_URI");
    if (fullUri.empty()) return "";
    if (!isAllowedContainerCredentialsUrl(fullUri)) {
      static bool warned = false;
      if (!warned) {
        CDBWarning("Ignoring AWS_CONTAINER_CREDENTIALS_FULL_URI: over http only the loopback interface and the ECS and EKS endpoints are allowed");
        warned = true;
      }
      return "";
    }
    return fullUri;
  }

  /* Provider env: the credentials in the environment */
  static AwsCredentials fromEnvironment() {
    return {getEnvironment("AWS_ACCESS_KEY_ID"), getEnvironment("AWS_SECRET_ACCESS_KEY"), getEnvironment("AWS_SESSION_TOKEN"), "env"};
  }

  /* Provider container-role, AWS specific: the credentials of the role of the ECS task or EKS pod */
  static AwsCredentials fromContainerRole() {
    const std::string url = getContainerCredentialsUrl();
    if (url.empty()) return {};

    // Kept for the process. A forked process starts with the credentials of its parent, and fetches its own when they expire.
    static std::mutex mutex;
    static AwsCredentials cached;
    static time_t cachedExpiration = 0;
    static time_t lastFailure = 0;
    static std::string cachedUrl;
    std::lock_guard<std::mutex> lock(mutex);
    if (url != cachedUrl) {
      cached = {};
      cachedExpiration = 0;
      lastFailure = 0;
      cachedUrl = url;
    }
    const time_t now = time(nullptr);
    if (cached.isSet() && now < cachedExpiration - ADVISORY_REFRESH_SECONDS) return cached;
    // Fetching new credentials can fail; these can still be used for a while then
    const bool cachedUsable = cached.isSet() && now < cachedExpiration - MANDATORY_REFRESH_SECONDS;
    if (lastFailure != 0 && now < lastFailure + RETRY_AFTER_FAILURE_SECONDS) return cachedUsable ? cached : AwsCredentials();

    AwsCredentials fetched;
    time_t expiration = 0;
    if (!fetchContainerCredentials(url, fetched, expiration)) {
      lastFailure = now;
      if (cachedUsable) return cached;
      cached = {};
      return {};
    }
    fetched.method = "container-role";
    cached = fetched;
    cachedExpiration = expiration;
    lastFailure = 0;
    return cached;
  }

  struct CredentialProvider {
    const char *method;
    AwsCredentials (*load)();
  };

  // The chain, in the order of botocore
  static const CredentialProvider CREDENTIAL_PROVIDERS[] = {
      {"env", fromEnvironment},
      {"container-role", fromContainerRole},
  };

  /* Logs once per process, and again when it changes, where the credentials come from, like botocore does */
  static void logMethod(const std::string &method) {
    static std::mutex mutex;
    static std::string logged;
    std::lock_guard<std::mutex> lock(mutex);
    if (method == logged) return;
    logged = method;
    CDBDebug("Found S3 credentials via [%s]", method.c_str());
  }

  AwsCredentials getAwsCredentials() {
    for (const auto &provider: CREDENTIAL_PROVIDERS) {
      AwsCredentials credentials = provider.load();
      if (credentials.isSet()) {
        logMethod(provider.method);
        return credentials;
      }
    }
    return {};
  }

} // namespace Kerchunk
