/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Decoding of Zarr chunks: compressors, filters and checksums
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-11-19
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

#ifndef ZARRCODECS_H
#define ZARRCODECS_H

#include <string>
#include <vector>
#include "json.hpp"

namespace Zarr {

  /** The id of the filter (v2) or codec (v3) that stores strings of variable length, which the reader decodes itself */
  extern const char *VLEN_UTF8;

  /** One step of decoding a chunk */
  enum class Decoder {
    Zlib,
    Gzip,
    Zstd,
    Blosc,
    Unshuffle,   // Undoes the byte shuffle filter of numcodecs
    StripCrc32c, // Removes the checksum of 4 bytes that the crc32c codec of Zarr v3 puts after the data. It is not verified.
  };

  struct DecodeStep {
    Decoder decoder;
    size_t elementSize = 0; // For Unshuffle: the size in bytes of the elements that were shuffled
  };

  /**
   * The steps that decode a chunk of a Zarr v2 array, from the compressor (null or an object with "id") and the filters (null
   * or a list of objects with "id") of its .zarray. The vlen-utf8 filter is left to the caller.
   * @return Empty when the chunks can be decoded, otherwise the reason why not.
   */
  std::string getDecodeSteps(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::vector<DecodeStep> &steps);

  /**
   * Adds the step that undoes one codec of a Zarr v3 array that works on the bytes of a chunk (gzip, zstd, blosc, crc32c, and
   * the zlib, gzip, zstd, blosc and shuffle codecs of numcodecs). The codecs are given in the order of the metadata, which is
   * the order of encoding; the steps come out in the order of decoding.
   * @param name The name of the codec
   * @param configuration The configuration of the codec, or null
   * @return Empty when the codec can be decoded, otherwise the reason why not.
   */
  std::string addDecodeStepV3(const std::string &name, const nlohmann::ordered_json &configuration, std::vector<DecodeStep> &steps);

  /**
   * Decodes a chunk as it is stored to the bytes of the array. zlib and gzip are inflated with libdeflate when adaguc-server
   * was built with it and the size of the chunk is known, which is about 2.5 times faster than zlib; otherwise with zlib.
   * Thread safe.
   * @param steps The steps, in the order of decoding
   * @param data The stored chunk, replaced by the decoded chunk
   * @param expectedSize The size of the decoded chunk in bytes, or 0 when not known in advance
   * @return Empty on success, otherwise the error.
   */
  std::string decodeChunk(const std::vector<DecodeStep> &steps, std::string &data, size_t expectedSize);

  /** The same for the compressor and filters of a Zarr v2 array, see getDecodeSteps */
  std::string decodeChunk(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::string &data, size_t expectedSize);

  /**
   * Decodes a chunk that was encoded with the vlen-utf8 filter: a little endian uint32 with the number of strings, followed
   * by a little endian uint32 length and the bytes of every string.
   * @return Empty on success, otherwise the error.
   */
  std::string decodeVlenUtf8(const std::string &data, std::vector<std::string> &strings);

} // namespace Zarr

#endif
