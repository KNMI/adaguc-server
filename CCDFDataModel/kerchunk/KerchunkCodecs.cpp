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

#include "KerchunkCodecs.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <zlib.h>
#ifdef ADAGUC_HAVE_ZSTD
#include <zstd.h>
#endif
#ifdef ADAGUC_HAVE_BLOSC
#include <blosc.h>
#endif

namespace Kerchunk {

  const char *VLEN_UTF8 = "vlen-utf8";

  /* Without a known size, a chunk may decompress to this many bytes */
  static const size_t MAX_SIZE_WHEN_UNKNOWN = 256 * 1024 * 1024;

  static std::string getId(const nlohmann::ordered_json &codec) {
    if (!codec.is_object() || !codec.contains("id") || !codec["id"].is_string()) return "";
    return codec["id"].get<std::string>();
  }

  /* The decoder of a compressor by its numcodecs id; false when this build cannot decode it */
  static bool getDecompressor(const std::string &id, Decoder &decoder) {
    if (id == "zlib") {
      decoder = Decoder::Zlib;
      return true;
    }
    if (id == "gzip") {
      decoder = Decoder::Gzip;
      return true;
    }
#ifdef ADAGUC_HAVE_ZSTD
    if (id == "zstd") {
      decoder = Decoder::Zstd;
      return true;
    }
#endif
#ifdef ADAGUC_HAVE_BLOSC
    if (id == "blosc") {
      decoder = Decoder::Blosc;
      return true;
    }
#endif
    return false;
  }

  static std::string notSupported(const char *what, const nlohmann::ordered_json &codec) {
    const std::string id = getId(codec);
    std::string message = std::string(what) + " [" + codec.dump() + "] is not supported";
    if (id == "zstd" || id == "blosc") message += ": adaguc-server was built without the " + id + " library";
    return message;
  }

  std::string getDecodeSteps(const nlohmann::ordered_json &compressor, const nlohmann::ordered_json &filters, std::vector<DecodeStep> &steps) {
    steps.clear();
    // The compressor encoded last, so it decodes first
    if (!compressor.is_null()) {
      Decoder decoder;
      if (!getDecompressor(getId(compressor), decoder)) return notSupported("compressor", compressor);
      steps.push_back({decoder});
    }
    if (filters.is_null()) return "";
    if (!filters.is_array()) return "filters [" + filters.dump() + "] is not a list";
    // The filters are undone in reverse order
    for (auto filter = filters.rbegin(); filter != filters.rend(); ++filter) {
      const std::string id = getId(*filter);
      Decoder decoder;
      if (id == "shuffle") {
        const auto &elementSize = filter->contains("elementsize") ? (*filter)["elementsize"] : nlohmann::ordered_json();
        steps.push_back({Decoder::Unshuffle, elementSize.is_number_unsigned() ? elementSize.get<size_t>() : 4});
      } else if (id == "fletcher32") {
        steps.push_back({Decoder::StripChecksum});
      } else if (getDecompressor(id, decoder)) {
        steps.push_back({decoder});
      } else if (id != VLEN_UTF8) {
        return notSupported("filter", *filter);
      }
    }
    return "";
  }

  /* Inflates zlib (windowBits 15) or gzip (windowBits 15 + 16) data to at most maxSize bytes */
  static std::string inflateData(const std::string &input, int windowBits, size_t sizeHint, size_t maxSize, std::string &output) {
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, windowBits) != Z_OK) return "unable to initialize zlib";
    output.resize(sizeHint > 0 ? sizeHint : std::min(maxSize, std::max<size_t>(input.size() * 4, 1024)));
    stream.next_in = (Bytef *)input.data();
    stream.avail_in = (uInt)input.size();
    std::string error;
    while (true) {
      if (stream.total_out == output.size()) {
        if (output.size() >= maxSize) {
          // Only an error when there is more data: the stream may end exactly here
          unsigned char extra;
          stream.next_out = &extra;
          stream.avail_out = 1;
          const int result = inflate(&stream, Z_NO_FLUSH);
          if (stream.avail_out == 0) {
            error = "the chunk decompresses to more bytes than expected";
            stream.total_out--;
          } else if (result != Z_STREAM_END) {
            error = "zlib: the compressed data ends too early";
          }
          break;
        }
        output.resize(std::min(maxSize, output.size() * 2));
      }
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
  static std::string decompressZstd(const std::string &input, size_t sizeHint, size_t maxSize, std::string &output) {
    const unsigned long long frameSize = ZSTD_getFrameContentSize(input.data(), input.size());
    if (frameSize == ZSTD_CONTENTSIZE_ERROR) return "zstd: this is not zstd data";
    if (frameSize != ZSTD_CONTENTSIZE_UNKNOWN) {
      if (frameSize > maxSize) return "the chunk decompresses to more bytes than expected";
      output.resize(frameSize);
      const size_t result = ZSTD_decompress(output.data(), output.size(), input.data(), input.size());
      if (ZSTD_isError(result)) return std::string("zstd: ") + ZSTD_getErrorName(result);
      output.resize(result);
      return "";
    }
    // The size is not in the frame: decompress as a stream
    ZSTD_DCtx *context = ZSTD_createDCtx();
    if (context == nullptr) return "unable to initialize zstd";
    output.resize(sizeHint > 0 ? sizeHint : std::min(maxSize, std::max<size_t>(input.size() * 4, 1024)));
    ZSTD_inBuffer in = {input.data(), input.size(), 0};
    ZSTD_outBuffer out = {output.data(), output.size(), 0};
    std::string error;
    size_t result = 1;
    while (in.pos < in.size || (result != 0 && out.pos == out.size)) {
      if (out.pos == out.size) {
        if (output.size() >= maxSize) {
          error = "the chunk decompresses to more bytes than expected";
          break;
        }
        output.resize(std::min(maxSize, output.size() * 2));
        out.dst = output.data();
        out.size = output.size();
      }
      result = ZSTD_decompressStream(context, &out, &in);
      if (ZSTD_isError(result)) {
        error = std::string("zstd: ") + ZSTD_getErrorName(result);
        break;
      }
      if (result == 0 && in.pos == in.size) break;
    }
    output.resize(out.pos);
    ZSTD_freeDCtx(context);
    return error;
  }
#endif

#ifdef ADAGUC_HAVE_BLOSC
  static std::string decompressBlosc(const std::string &input, size_t maxSize, std::string &output) {
    size_t numBytes = 0, compressedBytes = 0, blockSize = 0;
    if (input.size() < BLOSC_MIN_HEADER_LENGTH) return "blosc: the compressed data is too short";
    blosc_cbuffer_sizes(input.data(), &numBytes, &compressedBytes, &blockSize);
    if (compressedBytes > input.size()) return "blosc: the compressed data ends too early";
    if (numBytes > maxSize) return "the chunk decompresses to more bytes than expected";
    output.resize(numBytes);
    // The _ctx variant does not need blosc_init and is thread safe
    if (numBytes > 0 && blosc_decompress_ctx(input.data(), output.data(), output.size(), 1) < 0) return "blosc: unable to decompress";
    return "";
  }
#endif

  /* Undoes the byte shuffle of HDF5 and numcodecs: the first bytes of all elements come first, then the second bytes, and so on */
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
      if (step.decoder == Decoder::StripChecksum) {
        // The checksum that HDF5 puts behind the chunk is not verified, like kerchunk does not verify it
        if (data.size() < 4) return "fletcher32: the chunk is too short to hold a checksum";
        data.resize(data.size() - 4);
        continue;
      }
      // What a decompressor gives is the chunk plus the checksums that are still to be removed. The NetCDF library puts the
      // checksum first in the pipeline of HDF5, so it is shuffled and deflated along with the data.
      size_t expectedHere = expectedSize;
      if (expectedHere > 0) {
        for (size_t later = index + 1; later < steps.size(); later++) {
          if (steps[later].decoder == Decoder::StripChecksum) expectedHere += 4;
        }
      }
      const size_t maxSize = expectedHere > 0 ? expectedHere : MAX_SIZE_WHEN_UNKNOWN;
      std::string decompressed, error;
      switch (step.decoder) {
      case Decoder::Zlib:
        error = inflateData(data, 15, expectedHere, maxSize, decompressed);
        break;
      case Decoder::Gzip:
        error = inflateData(data, 15 + 16, expectedHere, maxSize, decompressed);
        break;
#ifdef ADAGUC_HAVE_ZSTD
      case Decoder::Zstd:
        error = decompressZstd(data, expectedHere, maxSize, decompressed);
        break;
#endif
#ifdef ADAGUC_HAVE_BLOSC
      case Decoder::Blosc:
        error = decompressBlosc(data, maxSize, decompressed);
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

  std::string decodeVlenUtf8(const std::string &data, std::vector<std::string> &strings) {
    auto readUint32 = [&data](size_t position) {
      const unsigned char *bytes = (const unsigned char *)data.data() + position;
      return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    };
    if (data.size() < 4) return "vlen-utf8: the chunk is too short";
    const uint32_t count = readUint32(0);
    // Every string takes at least the four bytes of its length
    if ((size_t)count > (data.size() - 4) / 4) return "vlen-utf8: the chunk ends too early";
    strings.clear();
    strings.reserve(count);
    size_t position = 4;
    for (uint32_t index = 0; index < count; index++) {
      if (position + 4 > data.size()) return "vlen-utf8: the chunk ends too early";
      const uint32_t length = readUint32(position);
      position += 4;
      if (length > data.size() - position) return "vlen-utf8: the chunk ends too early";
      strings.emplace_back(data, position, length);
      position += length;
    }
    return "";
  }

} // namespace Kerchunk
