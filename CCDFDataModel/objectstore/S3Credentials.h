/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  The credentials that requests to S3 are signed with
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

#ifndef OBJECTSTORES3CREDENTIALS_H
#define OBJECTSTORES3CREDENTIALS_H

#include <ctime>
#include <string>

namespace ObjectStore {

  struct S3Credentials {
    std::string accessKeyId;
    std::string secretAccessKey;
    std::string sessionToken; // Empty for long-term credentials
    std::string method;       // The provider they come from, as botocore names it: "env" or "container-role"
    bool isSet() const { return !accessKeyId.empty() && !secretAccessKey.empty(); }
  };

  /**
   * The credentials that requests to S3 are signed with, from the first provider in this chain that has them. The
   * providers follow the ones of the same name in botocore, the library that boto3 uses:
   *
   * 1. env: the environment variables AWS_ACCESS_KEY_ID and AWS_SECRET_ACCESS_KEY, and AWS_SESSION_TOKEN for temporary
   *    credentials. Also for S3 that is not at AWS.
   * 2. container-role, AWS specific: the container credentials endpoint, as ECS and Fargate give it to a task with a
   *    task role (AWS_CONTAINER_CREDENTIALS_RELATIVE_URI), and as EKS Pod Identity gives it
   *    (AWS_CONTAINER_CREDENTIALS_FULL_URI with AWS_CONTAINER_AUTHORIZATION_TOKEN_FILE or AWS_CONTAINER_AUTHORIZATION_TOKEN).
   *    These are temporary credentials: they are kept in the process and fetched again from 15 minutes before they
   *    expire. When that fails, they are used until 10 minutes before they expire.
   *
   * The provider that gives the credentials is logged once per process. Without credentials, or when the endpoint
   * cannot be reached, the credentials are not set and requests are not signed. A failure is logged, and the endpoint is
   * not asked again for a minute.
   */
  S3Credentials getS3Credentials();

  /**
   * Reads the response of the container credentials endpoint:
   * {"AccessKeyId": "...", "SecretAccessKey": "...", "Token": "...", "Expiration": "2026-12-16T15:00:00Z"}
   *
   * @return false, with the problem in error, when a field is missing or the expiration is not a time
   */
  bool parseContainerCredentials(const std::string &body, S3Credentials &credentials, time_t &expiration, std::string &error);

  /**
   * True when credentials may be fetched from this URL, as the AWS SDKs decide for AWS_CONTAINER_CREDENTIALS_FULL_URI:
   * any https URL, and http only on the loopback interface or the addresses of the ECS and EKS credential endpoints.
   * Credentials are not sent to another host over plain http.
   */
  bool isAllowedContainerCredentialsUrl(const std::string &url);

} // namespace ObjectStore

#endif
