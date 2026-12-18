/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Keeps decoded chunks in memory, so that reading them again does not fetch and decode them again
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

#ifndef KERCHUNKCHUNKCACHE_H
#define KERCHUNKCHUNKCACHE_H

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace Kerchunk {

  /**
   * Decoded chunks by key, up to a number of bytes; when full, the chunk that was used longest ago goes first.
   *
   * A request can read the same chunks more than once: a cube or time series over levels reads every level on its own, and
   * a file chunked per vertical column has all levels in every chunk. Without the cache each read fetches these chunks
   * again over the network and decompresses them again.
   *
   * The key says where a chunk comes from and how it is decoded (see the reader), so that the same chunk is found again
   * through any reference file, and a reference file that is written again does not get the chunks of the old one.
   */
  class ChunkCache {
  public:
    explicit ChunkCache(size_t maxBytes);

    /** The chunk, or nullptr when it is not in the cache. It stays valid until the next put. */
    std::shared_ptr<const std::string> get(const std::string &key);

    /** Keeps a chunk. A chunk larger than the cache is not kept. */
    void put(const std::string &key, std::string data);

    size_t getSize() const;
    size_t getNumberOfChunks() const;

  private:
    using Entry = std::pair<std::string, std::shared_ptr<const std::string>>;
    const size_t maxBytes;
    size_t bytes = 0;
    std::list<Entry> entries; // Most recently used first
    std::unordered_map<std::string, std::list<Entry>::iterator> byKey;
    mutable std::mutex mutex;
  };

  /** The size in bytes of the cache of this process: what ADAGUC_CHUNK_CACHE_MB says (see chunkCacheSize.h), 64 MB without it */
  size_t getChunkCacheSize();

  /** The cache of this process, for all reference files together. It gets its size when it is first used. */
  ChunkCache &getChunkCache();

} // namespace Kerchunk

#endif
