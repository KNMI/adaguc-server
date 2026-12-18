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

#include "KerchunkChunkCache.h"
#include "chunkCacheSize.h"

namespace Kerchunk {

  static const size_t DEFAULT_CHUNK_CACHE_BYTES = 64 * 1024 * 1024;

  ChunkCache::ChunkCache(size_t maxBytes) : maxBytes(maxBytes) {}

  std::shared_ptr<const std::string> ChunkCache::get(const std::string &key) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = byKey.find(key);
    if (found == byKey.end()) return nullptr;
    entries.splice(entries.begin(), entries, found->second);
    return found->second->second;
  }

  void ChunkCache::put(const std::string &key, std::string data) {
    std::lock_guard<std::mutex> lock(mutex);
    if (data.size() > maxBytes) return;
    const auto found = byKey.find(key);
    if (found != byKey.end()) {
      bytes -= found->second->second->size();
      entries.erase(found->second);
      byKey.erase(found);
    }
    while (!entries.empty() && bytes + data.size() > maxBytes) {
      bytes -= entries.back().second->size();
      byKey.erase(entries.back().first);
      entries.pop_back();
    }
    bytes += data.size();
    entries.emplace_front(key, std::make_shared<const std::string>(std::move(data)));
    byKey[key] = entries.begin();
  }

  size_t ChunkCache::getSize() const {
    std::lock_guard<std::mutex> lock(mutex);
    return bytes;
  }

  size_t ChunkCache::getNumberOfChunks() const {
    std::lock_guard<std::mutex> lock(mutex);
    return entries.size();
  }

  size_t getChunkCacheSize() {
    const size_t asked = getChunkCacheSizeFromEnvironment();
    return asked != 0 ? asked : DEFAULT_CHUNK_CACHE_BYTES;
  }

  ChunkCache &getChunkCache() {
    static ChunkCache cache(getChunkCacheSize());
    return cache;
  }

} // namespace Kerchunk
