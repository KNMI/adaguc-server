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

#ifndef KERCHUNKBYTERANGEREADER_H
#define KERCHUNKBYTERANGEREADER_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Kerchunk {

  /** A part of a file on disk or of an object over HTTP(S) */
  struct ByteRange {
    std::string url;     // http://... or https://..., otherwise a path on disk
    uint64_t offset = 0; // The first byte
    uint64_t length = 0; // The number of bytes; 0 for everything from offset to the end
    // Not empty: an object on S3. The request is signed for this region when the environment has AWS_ACCESS_KEY_ID and
    // AWS_SECRET_ACCESS_KEY (and AWS_SESSION_TOKEN for temporary credentials). Without credentials it is not signed.
    std::string s3Region;
  };

  /** Called once for every range that was read, in any order. The callback may take the data. */
  using ByteRangeCallback = std::function<void(size_t index, std::string &data)>;

  /**
   * Reads the ranges and gives each to the callback.
   *
   * Over HTTP(S) the ranges are read with range requests, several at the same time. Ranges of the same object that lie next to
   * each other, or nearly so, are read with one request: for adaguc-server, which starts a process per request, a connection
   * costs more than some bytes that are not needed.
   *
   * A file or object that does not exist is an error, like a range that lies beyond its end.
   *
   * @return 0 on success, otherwise nonzero with the error logged. The callback may already have been called for some ranges.
   */
  int readByteRanges(const std::vector<ByteRange> &ranges, const ByteRangeCallback &callback);

  /** The number of requests that are done at the same time: ADAGUC_KERCHUNK_MAX_CONNECTIONS, 16 when that is not set */
  size_t getMaxConnections();

  /** The number of HTTP requests this process did, for tests and debug logging */
  size_t getNumberOfRequests();

  /** True for http:// and https:// */
  bool isHttpUrl(const std::string &url);

} // namespace Kerchunk

#endif
