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

#include "ZarrCodecs.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <zlib.h>
#ifdef ADAGUC_HAVE_LIBDEFLATE
#include <libdeflate.h>
#include <memory>
#endif
#ifdef ADAGUC_HAVE_ZSTD
#include <zstd.h>
#endif
#ifdef ADAGUC_HAVE_BLOSC
#include <blosc.h>
#endif

namespace Zarr {

  const char *VLEN_UTF8 = "vlen-utf8";

  static std::string getId(const nlohmann::ordered_json &codec) {
    if (!codec.is_object() || !codec.contains("id") || !codec["id"].is_string()) return "";
    return codec["id"].get<std::string>();
  }

  /* The decoder of a compressor by its name in Zarr v2 and v3; false when this build cannot decode it */
  static bool getDecompressor(const std::string &name, Decoder &decoder) {
    if (name == "zlib") {
      decoder = Decoder::Zlib;
      return true;
    }
    if (name == "gzip") {
      decoder = Decoder::Gzip;
      return true;
    }
#ifdef ADAGUC_HAVE_ZSTD
    if (name == "zstd") {
      decoder = Decoder::Zstd;
      return true;
    }
#endif
#ifdef ADAGUC_HAVE_BLOSC
    if (name == "blosc") {
      decoder = Decoder::Blosc;
      return true;
    }
#endif
    return false;
  }

  /* The size of the elements that the shuffle filter of numcodecs shuffled */
  static size_t getShuffleElementSize(const nlohmann::ordered_json &configuration) {
    if (configuration.is_object() && configuration.contains("elementsize") && configuration["elementsize"].is_number_unsigned()) return configuration["elementsize"].get<size_t>();
    return 4;
  }

  std::string getDecodeSteps(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::vector<DecodeStep> &steps) {
    steps.clear();
    if (!compressor.is_null()) {
      Decoder decoder;
      if (!getDecompressor(getId(compressor), decoder)) return "compressor [" + compressor.dump() + "] is not supported";
      steps.push_back({decoder});
    }
    if (filters.is_null()) return "";
    if (!filters.is_array()) return "filters [" + filters.dump() + "] is not a list";
    // The filters are undone after decompressing, the last one first
    for (auto filter = filters.rbegin(); filter != filters.rend(); ++filter) {
      const std::string id = getId(*filter);
      if (id == "shuffle") {
        steps.push_back({Decoder::Unshuffle, getShuffleElementSize(*filter)});
      } else if (id != "bitround" && id != VLEN_UTF8) {
        // bitround only zeroes bits when encoding: decoding does nothing
        return "filter [" + filter->dump() + "] is not supported";
      }
    }
    return "";
  }

  std::string addDecodeStepV3(const std::string &name, const nlohmann::ordered_json &configuration, std::vector<DecodeStep> &steps) {
    // The codecs of numcodecs, which zarr-python writes with this prefix, store chunks like their Zarr v2 namesakes
    static const std::string numcodecsPrefix = "numcodecs.";
    const std::string shortName = name.compare(0, numcodecsPrefix.size(), numcodecsPrefix) == 0 ? name.substr(numcodecsPrefix.size()) : name;
    DecodeStep step;
    if (name == "crc32c") {
      step = {Decoder::StripCrc32c};
    } else if (name == "numcodecs.shuffle") {
      step = {Decoder::Unshuffle, getShuffleElementSize(configuration)};
    } else if (!getDecompressor(shortName, step.decoder)) {
      return "codec [" + name + "] is not supported";
    }
    // The last codec that encoded is the first to decode
    steps.insert(steps.begin(), step);
    return "";
  }

#ifdef ADAGUC_HAVE_LIBDEFLATE
  /*
   * Inflates zlib or gzip data with libdeflate, which is about 2.5 times faster than zlib but has to know the size of the
   * output beforehand: for a chunk that is the size the array gives. Returns false when it cannot do it, for example when
   * the data is larger than expected; zlib then inflates it and tells what is wrong.
   */
  static bool inflateWithLibdeflate(const std::string &input, bool gzip, size_t expectedSize, std::string &output) {
    if (expectedSize == 0) return false;
    thread_local std::unique_ptr<libdeflate_decompressor, void (*)(libdeflate_decompressor *)> decompressor(libdeflate_alloc_decompressor(), libdeflate_free_decompressor);
    if (decompressor == nullptr) return false;
    output.resize(expectedSize);
    size_t actualSize = 0;
    const libdeflate_result result = gzip ? libdeflate_gzip_decompress(decompressor.get(), input.data(), input.size(), output.data(), output.size(), &actualSize)
                                          : libdeflate_zlib_decompress(decompressor.get(), input.data(), input.size(), output.data(), output.size(), &actualSize);
    if (result != LIBDEFLATE_SUCCESS) return false;
    output.resize(actualSize);
    return true;
  }
#endif

  /* Inflates zlib (windowBits 15) or gzip (windowBits 15 + 16) data */
  static std::string inflateData(const std::string &input, int windowBits, size_t expectedSize, std::string &output) {
#ifdef ADAGUC_HAVE_LIBDEFLATE
    if (inflateWithLibdeflate(input, windowBits > 15, expectedSize, output)) return "";
#endif
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, windowBits) != Z_OK) return "unable to initialize zlib";
    output.resize(expectedSize > 0 ? expectedSize : std::max<size_t>(input.size() * 4, 1024));
    stream.next_in = (Bytef *)input.data();
    stream.avail_in = (uInt)input.size();
    std::string error;
    while (true) {
      if (stream.total_out == output.size()) output.resize(output.size() * 2);
      stream.next_out = (Bytef *)output.data() + stream.total_out;
      stream.avail_out = (uInt)(output.size() - stream.total_out);
      const int result = inflate(&stream, Z_NO_FLUSH);
      if (result == Z_STREAM_END) break;
      if (result != Z_OK && result != Z_BUF_ERROR) {
        error = std::string("zlib: ") + (stream.msg != nullptr ? stream.msg : "unable to inflate");
        break;
      }
      if (stream.avail_in == 0 && stream.avail_out > 0) {
        error = "zlib: the compressed data ends too early";
        break;
      }
    }
    output.resize(stream.total_out);
    inflateEnd(&stream);
    return error;
  }

#ifdef ADAGUC_HAVE_ZSTD
  static std::string decompressZstd(const std::string &input, size_t expectedSize, std::string &output) {
    const unsigned long long frameSize = ZSTD_getFrameContentSize(input.data(), input.size());
    if (frameSize != ZSTD_CONTENTSIZE_UNKNOWN && frameSize != ZSTD_CONTENTSIZE_ERROR) {
      output.resize(frameSize);
      const size_t result = ZSTD_decompress(output.data(), output.size(), input.data(), input.size());
      if (ZSTD_isError(result)) return std::string("zstd: ") + ZSTD_getErrorName(result);
      output.resize(result);
      return "";
    }
    // The size is not in the frame: decompress as a stream
    ZSTD_DCtx *context = ZSTD_createDCtx();
    if (context == nullptr) return "unable to initialize zstd";
    output.resize(expectedSize > 0 ? expectedSize : std::max<size_t>(input.size() * 4, 1024));
    ZSTD_inBuffer in = {input.data(), input.size(), 0};
    ZSTD_outBuffer out = {output.data(), output.size(), 0};
    std::string error;
    while (in.pos < in.size) {
      if (out.pos == out.size) {
        output.resize(output.size() * 2);
        out.dst = output.data();
        out.size = output.size();
      }
      const size_t result = ZSTD_decompressStream(context, &out, &in);
      if (ZSTD_isError(result)) {
        error = std::string("zstd: ") + ZSTD_getErrorName(result);
        break;
      }
    }
    output.resize(out.pos);
    ZSTD_freeDCtx(context);
    return error;
  }
#endif

#ifdef ADAGUC_HAVE_BLOSC
  static std::string decompressBlosc(const std::string &input, std::string &output) {
    size_t numBytes = 0, compressedBytes = 0, blockSize = 0;
    if (input.size() < BLOSC_MIN_HEADER_LENGTH) return "blosc: the compressed data is too short";
    blosc_cbuffer_sizes(input.data(), &numBytes, &compressedBytes, &blockSize);
    if (compressedBytes > input.size()) return "blosc: the compressed data ends too early";
    output.resize(numBytes);
    // The _ctx variant is thread safe, unlike blosc_decompress
    if (numBytes > 0 && blosc_decompress_ctx(input.data(), output.data(), output.size(), 1) < 0) return "blosc: unable to decompress";
    return "";
  }
#endif

  /* Undoes the byte shuffle of numcodecs: the first bytes of all elements come first, then the second bytes, and so on */
  static void unshuffle(std::string &data, size_t elementSize) {
    if (elementSize <= 1) return;
    const size_t numElements = data.size() / elementSize;
    std::string output(data.size(), 0);
    for (size_t byte = 0; byte < elementSize; byte++) {
      const char *source = data.data() + byte * numElements;
      char *destination = output.data() + byte;
      for (size_t element = 0; element < numElements; element++) {
        destination[element * elementSize] = source[element];
      }
    }
    // Bytes that do not make up a whole element are not shuffled
    const size_t shuffled = numElements * elementSize;
    memcpy(output.data() + shuffled, data.data() + shuffled, data.size() - shuffled);
    data.swap(output);
  }

  std::string decodeChunk(const std::vector<DecodeStep> &steps, std::string &data, size_t expectedSize) {
    for (size_t index = 0; index < steps.size(); index++) {
      const DecodeStep &step = steps[index];
      if (step.decoder == Decoder::Unshuffle) {
        unshuffle(data, step.elementSize);
        continue;
      }
      if (step.decoder == Decoder::StripCrc32c) {
        if (data.size() < 4) return "crc32c: the chunk is too short to hold a checksum";
        data.resize(data.size() - 4);
        continue;
      }
      // What a decompressor gives is the chunk plus the checksums that are still to be removed
      size_t expectedHere = expectedSize;
      if (expectedHere > 0) {
        for (size_t later = index + 1; later < steps.size(); later++) {
          if (steps[later].decoder == Decoder::StripCrc32c) expectedHere += 4;
        }
      }
      std::string decompressed, error;
      switch (step.decoder) {
      case Decoder::Zlib:
        error = inflateData(data, 15, expectedHere, decompressed);
        break;
      case Decoder::Gzip:
        error = inflateData(data, 15 + 16, expectedHere, decompressed);
        break;
#ifdef ADAGUC_HAVE_ZSTD
      case Decoder::Zstd:
        error = decompressZstd(data, expectedHere, decompressed);
        break;
#endif
#ifdef ADAGUC_HAVE_BLOSC
      case Decoder::Blosc:
        error = decompressBlosc(data, decompressed);
        break;
#endif
      default:
        error = "this compression is not supported";
      }
      if (!error.empty()) return error;
      data.swap(decompressed);
    }
    return "";
  }

  std::string decodeChunk(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::string &data, size_t expectedSize) {
    std::vector<DecodeStep> steps;
    const std::string problem = getDecodeSteps(compressor, filters, steps);
    return problem.empty() ? decodeChunk(steps, data, expectedSize) : problem;
  }

  std::string decodeVlenUtf8(const std::string &data, std::vector<std::string> &strings) {
    auto readUint32 = [&data](size_t position) {
      const unsigned char *bytes = (const unsigned char *)data.data() + position;
      return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    };
    if (data.size() < 4) return "vlen-utf8: the chunk is too short";
    const uint32_t count = readUint32(0);
    strings.clear();
    strings.reserve(count);
    size_t position = 4;
    for (uint32_t index = 0; index < count; index++) {
      if (position + 4 > data.size()) return "vlen-utf8: the chunk ends too early";
      const uint32_t length = readUint32(position);
      position += 4;
      if (position + length > data.size()) return "vlen-utf8: the chunk ends too early";
      strings.emplace_back(data, position, length);
      position += length;
    }
    return "";
  }

} // namespace Zarr
