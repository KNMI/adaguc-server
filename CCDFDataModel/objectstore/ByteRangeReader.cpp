/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reads parts of files on disk and of objects over HTTP(S) or S3, in parallel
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

#include "ByteRangeReader.h"
#include "ObjectStoreUtils.h"
#include "S3Credentials.h"
#include "CDebugger.h"
#include "CTString.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <curl/curl.h>
#include <fcntl.h>
#include <map>
#include <memory>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ObjectStore {

  static const long CONNECT_TIMEOUT_SECONDS = 10;
  static const long REQUEST_TIMEOUT_SECONDS = 120;
  static const int MAX_ATTEMPTS = 3;
  static const size_t DEFAULT_MAX_CONNECTIONS = 16;
  // Ranges of one object with at most this many bytes between them are read with one request
  static const uint64_t MAX_GAP_BYTES = 64 * 1024;
  // ... up to this size, so that a large read is still spread over several connections
  static const uint64_t MAX_REQUEST_BYTES = 16 * 1024 * 1024;
  // A file or object that is read whole, or that a server sends whole because it does not do range requests, can have
  // at most this many bytes: it is kept in memory. Ranges have no limit, their size is what the reference file says.
  static const uint64_t MAX_WHOLE_OBJECT_BYTES = 512 * 1024 * 1024;

  static size_t numberOfRequests = 0;

  size_t getMaxConnections() {
    static const size_t maxConnections = [] {
      const std::string value = getEnvironment("ADAGUC_OBJECTSTORE_MAX_CONNECTIONS");
      if (value.empty()) return DEFAULT_MAX_CONNECTIONS;
      char *end = nullptr;
      const long long parsed = strtoll(value.c_str(), &end, 10);
      if (end == value.c_str() || *end != 0 || parsed < 1) {
        CDBWarning("Ignoring ADAGUC_OBJECTSTORE_MAX_CONNECTIONS=[%s], expected a whole number above 0", value.c_str());
        return DEFAULT_MAX_CONNECTIONS;
      }
      return (size_t)parsed;
    }();
    return maxConnections;
  }

  size_t getNumberOfRequests() { return numberOfRequests; }

  /* Ranges of one file or object that are read in one go: the bytes from offset to end, or to the end of the file when toEnd */
  struct Group {
    std::string url, s3Region;
    uint64_t offset = 0, end = 0;
    bool toEnd = false;
    std::vector<size_t> members; // Indices in the ranges
  };

  /* Groups the ranges per file or object. With merge, ranges that lie close to each other share a group. */
  static std::vector<Group> makeGroups(const std::vector<ByteRange> &ranges, const std::vector<size_t> &indices, bool merge) {
    std::vector<size_t> sorted = indices;
    std::sort(sorted.begin(), sorted.end(), [&ranges](size_t a, size_t b) {
      const ByteRange &left = ranges[a], &right = ranges[b];
      if (left.url != right.url) return left.url < right.url;
      if (left.s3Region != right.s3Region) return left.s3Region < right.s3Region;
      return left.offset < right.offset;
    });
    std::vector<Group> groups;
    for (const size_t index: sorted) {
      const ByteRange &range = ranges[index];
      const bool toEnd = range.length == 0;
      const uint64_t end = range.offset + range.length;
      Group *last = groups.empty() ? nullptr : &groups.back();
      const bool sameObject = last != nullptr && last->url == range.url && last->s3Region == range.s3Region;
      bool fits = false;
      if (sameObject && last->toEnd) {
        fits = true; // The group already reads to the end, and this range starts later
      } else if (sameObject && merge && !toEnd) {
        fits = range.offset <= last->end + MAX_GAP_BYTES && std::max(end, last->end) - last->offset <= MAX_REQUEST_BYTES;
      } else if (sameObject && !merge) {
        fits = true; // On disk a group is a file that is opened once
      }
      if (!fits) {
        groups.push_back({range.url, range.s3Region, range.offset, end, toEnd, {}});
        last = &groups.back();
      }
      last->end = std::max(last->end, end);
      last->toEnd = last->toEnd || toEnd;
      last->members.push_back(index);
    }
    return groups;
  }

  /*******************************************************************************************************************
   * Files on disk
   *******************************************************************************************************************/

  static int readLocalRanges(const std::vector<ByteRange> &ranges, const std::vector<size_t> &indices, const ByteRangeCallback &callback) {
    for (const Group &group: makeGroups(ranges, indices, false)) {
      const int file = open(group.url.c_str(), O_RDONLY | O_CLOEXEC);
      struct stat fileStatus;
      if (file < 0 || fstat(file, &fileStatus) != 0 || !S_ISREG(fileStatus.st_mode)) {
        logReadFailure(group.url, file < 0 ? strerror(errno) : "this is not a file");
        if (file >= 0) close(file);
        return 1;
      }
      const uint64_t fileSize = (uint64_t)fileStatus.st_size;
      for (const size_t index: group.members) {
        const ByteRange &range = ranges[index];
        if (range.offset > fileSize || range.length > fileSize - range.offset) {
          logReadFailure(range.url,
                         "bytes " + std::to_string(range.offset) + " to " + std::to_string(range.offset + range.length) + " were asked, but the file has " + std::to_string(fileSize) + " bytes");
          close(file);
          return 1;
        }
        if (range.length == 0 && fileSize - range.offset > MAX_WHOLE_OBJECT_BYTES) {
          logReadFailure(range.url, "the file is read whole and is larger than " + std::to_string(MAX_WHOLE_OBJECT_BYTES) + " bytes");
          close(file);
          return 1;
        }
        std::string data(range.length == 0 ? fileSize - range.offset : range.length, 0);
        size_t done = 0;
        while (done < data.size()) {
          const ssize_t count = pread(file, data.data() + done, data.size() - done, (off_t)(range.offset + done));
          if (count < 0 && errno == EINTR) continue;
          if (count <= 0) {
            logReadFailure(range.url, count < 0 ? strerror(errno) : "the file ends too early");
            close(file);
            return 1;
          }
          done += (size_t)count;
        }
        callback(index, data);
      }
      close(file);
    }
    return 0;
  }

  /*******************************************************************************************************************
   * HTTP(S), optionally signed for S3
   *******************************************************************************************************************/

  /**
   * One multi handle for the whole process: its connection cache keeps connections open between reads, so that the chunks are
   * read over the connection that the reference file came over.
   */
  static CURLM *getMultiHandle() {
    static CURLM *multi = nullptr;
    static pid_t owner = 0;
    if (multi != nullptr && owner != getpid()) {
      // This is a forked child: the connections in the handle belong to the parent. Leave them alone and start over.
      multi = nullptr;
    }
    if (multi == nullptr) {
      multi = curl_multi_init();
      if (multi == nullptr) return nullptr;
      curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, (long)getMaxConnections());
      curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, (long)getMaxConnections());
      owner = getpid();
    }
    return multi;
  }

  static bool isRetryable(CURLcode result, long httpStatus) {
    if (result == CURLE_OK) return httpStatus >= 500 || httpStatus == 429;
    return result == CURLE_COULDNT_CONNECT || result == CURLE_SEND_ERROR || result == CURLE_RECV_ERROR || result == CURLE_GOT_NOTHING || result == CURLE_PARTIAL_FILE ||
           result == CURLE_OPERATION_TIMEDOUT || result == CURLE_SSL_CONNECT_ERROR || result == CURLE_HTTP2 || result == CURLE_HTTP2_STREAM;
  }

  struct Transfer {
    const Group *group = nullptr;
    std::string body;
    int attempts = 0;
    bool added = false;
    CURL *curl = nullptr;
    struct curl_slist *headers = nullptr;            // curl does not copy the list of headers, so it lives as long as the transfer
    bool tooLarge = false;                           // The response was stopped because it is larger than what may be kept
    uint64_t maxWholeBytes = MAX_WHOLE_OBJECT_BYTES; // The most bytes of a response that is not the range that was asked
    char errorBuffer[CURL_ERROR_SIZE] = "";
    ~Transfer() { curl_slist_free_all(headers); }
  };

  /*
   * Appends what was received to the body of the transfer. A response to a range request (206) has the bytes that were
   * asked; anything else, like a whole object from a server that does not do range requests, may have MAX_WHOLE_OBJECT_BYTES.
   * A larger response is stopped, so that a server cannot make this process keep any amount of data.
   */
  static size_t appendToBody(char *data, size_t size, size_t count, void *destination) {
    Transfer *transfer = static_cast<Transfer *>(destination);
    const size_t bytes = size * count;
    long httpStatus = 0;
    curl_easy_getinfo(transfer->curl, CURLINFO_RESPONSE_CODE, &httpStatus);
    const Group &group = *transfer->group;
    const uint64_t maxBytes = httpStatus == 206 && !group.toEnd ? group.end - group.offset : transfer->maxWholeBytes;
    if (transfer->body.size() + bytes > maxBytes) {
      transfer->tooLarge = true;
      return 0; // Makes curl stop the transfer
    }
    transfer->body.append(data, bytes);
    return bytes;
  }

  static void setOptions(Transfer &transfer, const S3Credentials &credentials) {
    const Group &group = *transfer.group;
    CURL *curl = transfer.curl;
    curl_easy_setopt(curl, CURLOPT_URL, group.url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, CONNECT_TIMEOUT_SECONDS);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, REQUEST_TIMEOUT_SECONDS);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#endif
    // Redirects are followed, except for signed requests: the signature is for the host it was made for
    const bool sign = !group.s3Region.empty() && credentials.isSet();
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, sign ? 0L : 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendToBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, transfer.errorBuffer);
    curl_easy_setopt(curl, CURLOPT_PRIVATE, &transfer);
    if (group.offset > 0 || !group.toEnd) {
      const std::string range = std::to_string(group.offset) + "-" + (group.toEnd ? "" : std::to_string(group.end - 1));
      curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    }
    if (sign) signForS3(curl, group.s3Region, credentials, transfer.headers);
  }

  /* Logs why a request failed that is not tried again */
  static void logRequestFailure(const Transfer &transfer, CURLcode result, long httpStatus) {
    const Group &group = *transfer.group;
    if (transfer.tooLarge && httpStatus == 206) {
      logReadFailure(group.url, "the response has more bytes than were asked");
    } else if (transfer.tooLarge && transfer.maxWholeBytes < MAX_WHOLE_OBJECT_BYTES) {
      logReadFailure(group.url, "the server does not do range requests");
    } else if (transfer.tooLarge) {
      logReadFailure(group.url, "the object is read whole and is larger than " + std::to_string(MAX_WHOLE_OBJECT_BYTES) + " bytes");
    } else if (result != CURLE_OK) {
      // What curl says in detail names hosts and addresses: that is for the log
      logReadFailure(group.url, curl_easy_strerror(result), transfer.errorBuffer);
    } else if (httpStatus == 404) {
      logReadFailure(group.url, "it does not exist (HTTP status 404)");
    } else if (httpStatus == 416) {
      logReadFailure(group.url, "bytes " + std::to_string(group.offset) + " to " + std::to_string(group.end) + " were asked, but the object is smaller (HTTP status 416)");
    } else {
      logReadFailure(group.url, "HTTP status " + std::to_string(httpStatus), transfer.body);
    }
  }

  /* Gives the ranges of a group from the body of its response. Returns the problem, or empty. */
  static std::string deliver(const std::vector<ByteRange> &ranges, const Group &group, long httpStatus, std::string &body, const ByteRangeCallback &callback) {
    // With 200 the server sent the whole object, either because that was asked or because it does not do range requests
    const uint64_t bodyOffset = httpStatus == 206 ? group.offset : 0;
    if (httpStatus == 200 && group.offset > 0 && body.size() < group.offset) return "the object has " + std::to_string(body.size()) + " bytes";
    for (size_t member = 0; member < group.members.size(); member++) {
      const size_t index = group.members[member];
      const ByteRange &range = ranges[index];
      const uint64_t start = range.offset - bodyOffset;
      if (start > body.size() || range.length > body.size() - start) {
        return "bytes " + std::to_string(range.offset) + " to " + std::to_string(range.offset + range.length) + " were asked, but the response ends at byte " +
               std::to_string(bodyOffset + body.size());
      }
      const uint64_t length = range.length == 0 ? body.size() - start : range.length;
      if (group.members.size() == 1 && start == 0 && length == body.size()) {
        callback(index, body);
      } else {
        std::string data = body.substr(start, length);
        callback(index, data);
      }
    }
    return "";
  }

  static int readHttpRanges(const std::vector<ByteRange> &ranges, const std::vector<size_t> &indices, const ByteRangeCallback &callback) {
    CURLM *multi = getMultiHandle();
    if (multi == nullptr) {
      CDBError("Unable to initialize curl");
      return 1;
    }
    const std::vector<Group> groups = makeGroups(ranges, indices, true);
    // Only asked when something is on S3: the credentials can come from an endpoint
    bool onS3 = false;
    for (const Group &group: groups) onS3 = onS3 || !group.s3Region.empty();
    const S3Credentials credentials = onS3 ? getS3Credentials() : S3Credentials();
    const size_t maxActive = getMaxConnections();
    std::vector<std::unique_ptr<Transfer>> transfers(groups.size());
    size_t next = 0, active = 0;
    int status = 0;

    auto start = [&](Transfer &transfer) {
      transfer.body.clear();
      transfer.tooLarge = false;
      transfer.errorBuffer[0] = 0;
      transfer.attempts++;
      if (transfer.curl == nullptr) {
        transfer.curl = curl_easy_init();
        if (transfer.curl == nullptr) return false;
        setOptions(transfer, credentials);
      }
      if (curl_multi_add_handle(multi, transfer.curl) != CURLM_OK) return false;
      transfer.added = true;
      active++;
      numberOfRequests++;
      return true;
    };

    while (status == 0 && (next < groups.size() || active > 0)) {
      while (active < maxActive && next < groups.size()) {
        transfers[next] = std::make_unique<Transfer>();
        Transfer &transfer = *transfers[next];
        transfer.group = &groups[next];
        next++;
        if (!start(transfer)) {
          logReadFailure(transfer.group->url, "unable to start a request");
          status = 1;
          break;
        }
      }
      if (status != 0) break;

      int running = 0;
      CURLMcode multiResult = curl_multi_perform(multi, &running);
      if (multiResult != CURLM_OK) {
        CDBError("Unable to do requests: %s", curl_multi_strerror(multiResult));
        status = 1;
        break;
      }
      int queued = 0;
      while (CURLMsg *message = curl_multi_info_read(multi, &queued)) {
        if (message->msg != CURLMSG_DONE) continue;
        CURL *curl = message->easy_handle;
        const CURLcode result = message->data.result;
        Transfer *transfer = nullptr;
        curl_easy_getinfo(curl, CURLINFO_PRIVATE, (char **)&transfer);
        long httpStatus = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);
        curl_multi_remove_handle(multi, curl);
        transfer->added = false;
        active--;
        if (status != 0) continue;
        const std::string &url = transfer->group->url;
        if (result == CURLE_OK && (httpStatus == 200 || httpStatus == 206)) {
          const std::string problem = deliver(ranges, *transfer->group, httpStatus, transfer->body, callback);
          if (!problem.empty()) {
            logReadFailure(url, problem);
            status = 1;
          }
          curl_easy_cleanup(transfer->curl);
          transfer->curl = nullptr;
          transfer->body = std::string();
        } else if (transfer->attempts < MAX_ATTEMPTS && isRetryable(result, httpStatus)) {
          if (!start(*transfer)) {
            logReadFailure(url, "unable to start a request");
            status = 1;
          }
        } else {
          logRequestFailure(*transfer, result, httpStatus);
          status = 1;
        }
      }
      if (status == 0 && active > 0) {
        multiResult = curl_multi_poll(multi, nullptr, 0, 1000, nullptr);
        if (multiResult != CURLM_OK) {
          CDBError("Unable to wait for requests: %s", curl_multi_strerror(multiResult));
          status = 1;
        }
      }
    }

    // After an error, stop the requests that are still running
    for (auto &transfer: transfers) {
      if (transfer == nullptr || transfer->curl == nullptr) continue;
      if (transfer->added) curl_multi_remove_handle(multi, transfer->curl);
      curl_easy_cleanup(transfer->curl);
    }
    return status;
  }

  /*******************************************************************************************************************
   * The first bytes and the size
   *******************************************************************************************************************/

  static int readLocalStart(const ByteRange &file, std::string &data, uint64_t &size) {
    const int descriptor = open(file.url.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat fileStatus;
    if (descriptor < 0 || fstat(descriptor, &fileStatus) != 0 || !S_ISREG(fileStatus.st_mode)) {
      logReadFailure(file.url, descriptor < 0 ? strerror(errno) : "this is not a file");
      if (descriptor >= 0) close(descriptor);
      return 1;
    }
    size = (uint64_t)fileStatus.st_size;
    data.assign(std::min(size, file.length), 0);
    size_t done = 0;
    while (done < data.size()) {
      const ssize_t count = pread(descriptor, data.data() + done, data.size() - done, (off_t)done);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) {
        logReadFailure(file.url, count < 0 ? strerror(errno) : "the file ends too early");
        close(descriptor);
        return 1;
      }
      done += (size_t)count;
    }
    close(descriptor);
    return 0;
  }

  /* For CURLOPT_HEADERFUNCTION: takes the size of the object from "Content-Range: bytes 0-99/1234" into the uint64_t given as CURLOPT_HEADERDATA */
  static size_t readContentRange(char *data, size_t size, size_t count, void *destination) {
    static const char name[] = "content-range:";
    const size_t bytes = size * count, nameLength = sizeof(name) - 1;
    if (bytes > nameLength && strncasecmp(data, name, nameLength) == 0) {
      const std::string value(data + nameLength, bytes - nameLength);
      const auto slash = value.find('/');
      if (slash != std::string::npos && slash + 1 < value.size() && isdigit((unsigned char)value[slash + 1])) {
        *static_cast<uint64_t *>(destination) = strtoull(value.c_str() + slash + 1, nullptr, 10);
      }
    }
    return bytes;
  }

  /* Does one request and waits for it, with the multi handle: the connection is kept for the requests that follow */
  static CURLcode perform(CURLM *multi, CURL *curl) {
    if (curl_multi_add_handle(multi, curl) != CURLM_OK) return CURLE_FAILED_INIT;
    CURLcode result = CURLE_FAILED_INIT;
    bool isDone = false;
    while (!isDone) {
      int running = 0, queued = 0;
      if (curl_multi_perform(multi, &running) != CURLM_OK) break;
      while (CURLMsg *message = curl_multi_info_read(multi, &queued)) {
        if (message->msg != CURLMSG_DONE || message->easy_handle != curl) continue;
        result = message->data.result;
        isDone = true;
      }
      if (!isDone && curl_multi_poll(multi, nullptr, 0, 1000, nullptr) != CURLM_OK) break;
    }
    curl_multi_remove_handle(multi, curl);
    return result;
  }

  static int readHttpStart(const ByteRange &file, std::string &data, uint64_t &size) {
    CURLM *multi = getMultiHandle();
    if (multi == nullptr) {
      CDBError("Unable to initialize curl");
      return 1;
    }
    const Group group = {file.url, file.s3Region, 0, file.length, false, {}};
    const S3Credentials credentials = file.s3Region.empty() ? S3Credentials() : getS3Credentials();
    for (int attempt = 1;; attempt++) {
      Transfer transfer;
      transfer.group = &group;
      // A server that does not do range requests sends the whole object: that is only taken when it is as small as what was asked
      transfer.maxWholeBytes = file.length;
      transfer.curl = curl_easy_init();
      if (transfer.curl == nullptr) {
        logReadFailure(file.url, "unable to start a request");
        return 1;
      }
      setOptions(transfer, credentials);
      const uint64_t UNKNOWN = UINT64_MAX;
      uint64_t objectSize = UNKNOWN;
      curl_easy_setopt(transfer.curl, CURLOPT_HEADERFUNCTION, readContentRange);
      curl_easy_setopt(transfer.curl, CURLOPT_HEADERDATA, &objectSize);
      numberOfRequests++;
      const CURLcode result = perform(multi, transfer.curl);
      long httpStatus = 0;
      curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &httpStatus);
      curl_easy_cleanup(transfer.curl);
      transfer.curl = nullptr;
      if (result == CURLE_OK && httpStatus == 206 && objectSize != UNKNOWN && transfer.body.size() == std::min(objectSize, file.length)) {
        size = objectSize;
      } else if (result == CURLE_OK && httpStatus == 200) {
        size = transfer.body.size();
      } else if (attempt < MAX_ATTEMPTS && isRetryable(result, httpStatus)) {
        continue;
      } else if (result == CURLE_OK && httpStatus == 206) {
        logReadFailure(file.url, "the response does not have the bytes that were asked, or does not say how large the object is");
        return 1;
      } else {
        logRequestFailure(transfer, result, httpStatus);
        return 1;
      }
      data.swap(transfer.body);
      return 0;
    }
  }

  int readStart(const ByteRange &file, std::string &data, uint64_t &size) {
    if (file.length == 0) {
      CDBError("The number of bytes to read is not given");
      return 1;
    }
    return isHttpUrl(file.url) ? readHttpStart(file, data, size) : readLocalStart(file, data, size);
  }

  int readByteRanges(const std::vector<ByteRange> &ranges, const ByteRangeCallback &callback) {
    std::vector<size_t> local, remote;
    for (size_t index = 0; index < ranges.size(); index++) (isHttpUrl(ranges[index].url) ? remote : local).push_back(index);
    if (!local.empty() && readLocalRanges(ranges, local, callback) != 0) return 1;
    if (!remote.empty() && readHttpRanges(ranges, remote, callback) != 0) return 1;
    return 0;
  }

} // namespace ObjectStore
