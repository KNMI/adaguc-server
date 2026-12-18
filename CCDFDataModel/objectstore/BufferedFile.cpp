/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  A file on disk or an object over HTTP(S) that is read in blocks
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-18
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

#include "BufferedFile.h"
#include "ByteRangeReader.h"
#include "ObjectStoreUtils.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <vector>

namespace ObjectStore {

  void BufferedFile::keep(uint64_t block, std::string &data) {
    numberOfBytesRead += data.size();
    keptBytes += data.size();
    blocks[block].swap(data);
    order.push_back(block);
  }

  int BufferedFile::open(const std::string &fileUrl, const std::string &fileS3Region) {
    url = fileUrl;
    s3Region = fileS3Region;
    blocks.clear();
    order.clear();
    keptBytes = 0;
    isOpen = false;
    std::string data;
    if (readStart({url, 0, FIRST_BLOCKS * blockBytes, s3Region}, data, size) != 0) return 1;
    numberOfReads++;
    nextBlock = 0;
    for (uint64_t offset = 0; offset < data.size(); offset += blockBytes) {
      std::string block = data.substr(offset, blockBytes);
      keep(nextBlock++, block);
    }
    readAheadBlocks = FIRST_BLOCKS;
    isOpen = true;
    return 0;
  }

  /* Reads blocks, all with one call: over HTTP(S) that is at the same time, and blocks next to each other with one request */
  int BufferedFile::fetch(const std::vector<uint64_t> &missing) {
    if (missing.empty()) return 0;
    std::vector<ByteRange> ranges;
    for (const uint64_t block: missing) ranges.push_back({url, block * blockBytes, std::min(blockBytes, size - block * blockBytes), s3Region});
    numberOfReads++;
    return readByteRanges(ranges, [this, &missing](size_t index, std::string &data) { keep(missing[index], data); });
  }

  int BufferedFile::read(uint64_t offset, uint64_t length, char *destination) {
    if (!isOpen || offset > size || length > size - offset) {
      logReadFailure(url, isOpen ? "bytes " + std::to_string(offset) + " to " + std::to_string(offset + length) + " were asked, but it has " + std::to_string(size) + " bytes" : "it is not open");
      return 1;
    }
    if (length == 0) return 0;
    const uint64_t firstBlock = offset / blockBytes, lastBlock = (offset + length - 1) / blockBytes;
    std::vector<uint64_t> missing;
    for (uint64_t block = firstBlock; block <= lastBlock; block++) {
      if (blocks.count(block) == 0) missing.push_back(block);
    }
    if (!missing.empty()) {
      // A read that goes on where the previous one ended reads twice as far ahead; any other read only what was asked
      readAheadBlocks = missing.front() == nextBlock ? std::min(2 * readAheadBlocks, MAX_READ_AHEAD_BLOCKS) : 1;
      for (uint64_t block = lastBlock + 1; missing.size() < readAheadBlocks && block * blockBytes < size; block++) {
        if (blocks.count(block) == 0) missing.push_back(block);
      }
      nextBlock = missing.back() + 1;
      if (fetch(missing) != 0) return 1;
    }
    for (uint64_t block = firstBlock; block <= lastBlock; block++) {
      const std::string &data = blocks[block];
      const uint64_t blockStart = block * blockBytes;
      const uint64_t from = std::max(offset, blockStart), to = std::min(offset + length, blockStart + data.size());
      // A block that is shorter than it should be: the file changed while it was read
      if (to <= from || to != std::min(offset + length, blockStart + blockBytes)) {
        logReadFailure(url, "it changed while it was read");
        return 1;
      }
      memcpy(destination + (from - offset), data.data() + (from - blockStart), to - from);
    }
    // Only after the read: it may itself need more blocks than may be kept
    while (keptBytes > MAX_KEPT_BYTES && !order.empty()) {
      const auto oldest = blocks.find(order.front());
      order.pop_front();
      if (oldest == blocks.end()) continue;
      keptBytes -= oldest->second.size();
      blocks.erase(oldest);
    }
    return 0;
  }

  int BufferedFile::prefetch(const std::vector<uint64_t> &offsets, uint64_t length) {
    if (!isOpen || length == 0) return 0;
    std::set<uint64_t> missing;
    for (const uint64_t offset: offsets) {
      if (offset >= size) continue;
      const uint64_t end = std::min(size, offset + std::min(length, size - offset));
      for (uint64_t block = offset / blockBytes; block <= (end - 1) / blockBytes; block++) {
        if (blocks.count(block) == 0) missing.insert(block);
      }
    }
    return fetch(std::vector<uint64_t>(missing.begin(), missing.end()));
  }

} // namespace ObjectStore
