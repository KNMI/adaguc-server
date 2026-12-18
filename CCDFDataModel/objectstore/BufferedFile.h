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

#ifndef OBJECTSTOREBUFFEREDFILE_H
#define OBJECTSTOREBUFFEREDFILE_H

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace ObjectStore {

  /**
   * A file on disk or an object over HTTP(S) for a reader that does many small reads all over it, like the HDF5 library
   * when it reads the headers of a file. The file is read in blocks, with readByteRanges, and the blocks are kept: a read
   * only does a request for the blocks that are not there yet.
   *
   * The blocks are small, because the headers of a HDF5 file can be spread over the whole file in pieces of a few kB. Where
   * headers are together, at the start of a file, more is read with one request: the first request reads several blocks,
   * and a read that goes on where the previous one ended reads twice as many blocks as that one.
   */
  class BufferedFile {
  public:
    static constexpr uint64_t DEFAULT_BLOCK_BYTES = 32 * 1024;

    explicit BufferedFile(uint64_t blockBytes = DEFAULT_BLOCK_BYTES) : blockBytes(blockBytes == 0 ? DEFAULT_BLOCK_BYTES : blockBytes) {}

    /**
     * Reads the first blocks, which tells the size of the file.
     *
     * @param url http://... or https://..., otherwise a path on disk
     * @param s3Region Not empty: an object on S3, see ByteRange
     * @return 0 on success, otherwise nonzero with the error logged
     */
    int open(const std::string &url, const std::string &s3Region);

    const std::string &getUrl() const { return url; }
    const std::string &getS3Region() const { return s3Region; }
    uint64_t getSize() const { return size; }

    /**
     * Reads bytes of the file into the destination.
     *
     * @return 0 on success, otherwise nonzero with the error logged. Bytes beyond the end of the file are an error.
     */
    int read(uint64_t offset, uint64_t length, char *destination);

    /**
     * Reads the blocks with length bytes from each of the offsets, for reads that will follow. Over HTTP(S) these are read
     * at the same time, where the reads themselves would be done one after the other. What lies beyond the end of the file
     * is left out.
     *
     * @return 0 on success, otherwise nonzero with the error logged
     */
    int prefetch(const std::vector<uint64_t> &offsets, uint64_t length);

    /** The number of times that blocks were read, and the bytes that were read, for tests and debug logging */
    size_t getNumberOfReads() const { return numberOfReads; }
    uint64_t getNumberOfBytesRead() const { return numberOfBytesRead; }

  private:
    // The first request reads this many blocks
    static constexpr uint64_t FIRST_BLOCKS = 4;
    // The most blocks that are read along with the blocks that were asked
    static constexpr uint64_t MAX_READ_AHEAD_BLOCKS = 32;
    // Blocks are dropped, the oldest first, when more than this is kept
    static constexpr uint64_t MAX_KEPT_BYTES = 256 * 1024 * 1024;

    void keep(uint64_t block, std::string &data);
    int fetch(const std::vector<uint64_t> &missing);

    uint64_t blockBytes;
    std::string url, s3Region;
    uint64_t size = 0, keptBytes = 0, numberOfBytesRead = 0;
    uint64_t nextBlock = 0, readAheadBlocks = 1; // The block after the last read, and how many blocks that read
    size_t numberOfReads = 0;
    bool isOpen = false;
    std::unordered_map<uint64_t, std::string> blocks; // By the number of the block
    std::deque<uint64_t> order;                       // The blocks that are kept, the oldest first
  };

} // namespace ObjectStore

#endif
