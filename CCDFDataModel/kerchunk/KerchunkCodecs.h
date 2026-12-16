/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Decodes the chunks that kerchunk references point to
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

#ifndef KERCHUNKCODECS_H
#define KERCHUNKCODECS_H

#include "json.hpp"
#include <string>
#include <vector>

namespace Kerchunk {

  enum class Decoder { Zlib, Gzip, Zstd, Blosc, Unshuffle, StripChecksum };

  /** One step from a chunk as it is stored to the bytes of its elements */
  struct DecodeStep {
    Decoder decoder;
    size_t elementSize = 0; // For Unshuffle
  };

  /** The id of the filter that stores strings of any length */
  extern const char *VLEN_UTF8;

  /**
   * The steps that decode a chunk of an array, from the compressor and filters in its .zarray.
   *
   * Supported are what the NetCDF library writes in NetCDF4 files and what kerchunk and VirtualiZarr use for the data they put
   * in the reference file itself: zlib (deflate), shuffle, fletcher32, gzip, and zstd and blosc when adaguc-server was built
   * with these libraries.
   *
   * @return Empty on success, otherwise what is not supported
   */
  std::string getDecodeSteps(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::vector<DecodeStep> &steps);

  /**
   * Decodes a chunk in place.
   *
   * @param expectedSize The size of the decoded chunk, or 0 when that is not known (strings of any length). A chunk that
   * decompresses to more than this is refused, so that a damaged or crafted chunk cannot take all memory.
   * @return Empty on success, otherwise the problem
   */
  std::string decodeChunk(const std::vector<DecodeStep> &steps, std::string &data, size_t expectedSize);

  /** Splits a decoded chunk of the vlen-utf8 filter in its strings. Returns empty on success, otherwise the problem. */
  std::string decodeVlenUtf8(const std::string &data, std::vector<std::string> &strings);

} // namespace Kerchunk

#endif
