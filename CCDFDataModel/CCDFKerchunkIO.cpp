/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reads NetCDF3 and NetCDF4 files through kerchunk references, into the ADAGUC common data model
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

#include "CCDFKerchunkIO.h"
#include "CDFCopyData.h"
#include "CDebugger.h"
#include "CTString.h"
#include "objectstore/ByteRangeReader.h"
#include "kerchunk/KerchunkChunkCache.h"
#include "kerchunk/KerchunkCodecs.h"
#include "kerchunk/KerchunkReferences.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

using ordered_json = nlohmann::ordered_json;

static const bool CCDFKERCHUNKIO_DEBUG = false;

namespace Kerchunk {
  enum class Kind {
    Numeric,      // Numbers, booleans and single characters
    FixedBytes,   // Strings of a fixed number of bytes (dtype S)
    FixedUnicode, // Strings of a fixed number of UTF-32 characters (dtype U)
    VlenUtf8      // Strings of any length (dtype O with the vlen-utf8 filter)
  };

  /** How an array is stored, from its .zarray */
  struct Array {
    std::string key; // The path of the array, like group/temperature
    std::vector<size_t> shape, chunks;
    CDFType type = CDF_NONE;
    Kind kind = Kind::Numeric;
    size_t elementSize = 0; // Bytes of one element in a chunk; 0 for strings of any length
    bool swapBytes = false;
    bool fortranOrder = false; // In a chunk the first dimension varies fastest
    std::string separator = ".";
    std::vector<DecodeStep> decodeSteps; // From a chunk as stored to the bytes of its elements
    std::string fillBytes;               // One element of a chunk that is not there, in the byte order of this machine
    bool hasFillValue = false;           // The .zarray has a fill_value, which also marks missing data
    // A NetCDF variable char name(strings, length) that is read as strings, like the NetCDF reader does
    bool charsAsStrings = false;
    std::string unsupported; // Why the data cannot be read; empty when it can
    // What decides how a chunk is decoded: the same bytes of a file decode the same with the same signature
    std::string decodeSignature;
  };
} // namespace Kerchunk

namespace {

  const ordered_json &getOrNull(const ordered_json &object, const char *key) {
    static const ordered_json null;
    if (!object.is_object()) return null;
    const auto found = object.find(key);
    return found == object.end() ? null : *found;
  }

  /* A JSON number, boolean or one of the strings NaN, Infinity and -Infinity as double */
  bool jsonToDouble(const ordered_json &value, double &result) {
    if (value.is_number()) {
      result = value.get<double>();
      return true;
    }
    if (value.is_boolean()) {
      result = value.get<bool>() ? 1 : 0;
      return true;
    }
    if (value.is_string()) {
      const std::string text = value.get<std::string>();
      if (text == "NaN") {
        result = std::numeric_limits<double>::quiet_NaN();
      } else if (text == "Infinity") {
        result = std::numeric_limits<double>::infinity();
      } else if (text == "-Infinity") {
        result = -std::numeric_limits<double>::infinity();
      } else {
        return false;
      }
      return true;
    }
    return false;
  }

  template <typename T> bool jsonToNumber(const ordered_json &value, T &result) {
    if constexpr (std::is_integral_v<T>) {
      if (value.is_number_unsigned()) {
        result = (T)value.get<uint64_t>();
        return true;
      }
      if (value.is_number_integer()) {
        result = (T)value.get<int64_t>();
        return true;
      }
    }
    double number;
    if (!jsonToDouble(value, number)) return false;
    if constexpr (std::is_integral_v<T>) {
      if (!std::isfinite(number)) return false;
    }
    result = (T)number;
    return true;
  }

  template <typename T> std::string toBytes(T value) {
    std::string bytes(sizeof(T), 0);
    memcpy(bytes.data(), &value, sizeof(T));
    return bytes;
  }

  /* Calls visitor with a zero of the C type that holds the numbers of a CDF type. Returns false for types without numbers. */
  template <typename Visitor> bool visitNumericType(CDFType type, Visitor visitor) {
    switch (type) {
    case CDF_BYTE:
      visitor((int8_t)0);
      return true;
    case CDF_UBYTE:
      visitor((uint8_t)0);
      return true;
    case CDF_SHORT:
      visitor((int16_t)0);
      return true;
    case CDF_USHORT:
      visitor((uint16_t)0);
      return true;
    case CDF_INT:
      visitor((int32_t)0);
      return true;
    case CDF_UINT:
      visitor((uint32_t)0);
      return true;
    case CDF_INT64:
      visitor((int64_t)0);
      return true;
    case CDF_UINT64:
      visitor((uint64_t)0);
      return true;
    case CDF_FLOAT:
      visitor((float)0);
      return true;
    case CDF_DOUBLE:
      visitor((double)0);
      return true;
    default:
      return false;
    }
  }

  /* A number as one element of a CDF type, in the byte order of this machine */
  bool doubleToElement(double number, CDFType type, std::string &bytes) {
    return visitNumericType(type, [&](auto zero) { bytes = toBytes((decltype(zero))number); });
  }

  /* A JSON value as one element of a CDF type, in the byte order of this machine */
  bool jsonToElement(const ordered_json &value, CDFType type, std::string &bytes) {
    bool converted = false;
    visitNumericType(type, [&](auto zero) {
      decltype(zero) number;
      converted = jsonToNumber(value, number);
      if (converted) bytes = toBytes(number);
    });
    return converted;
  }

  /*
   * The _FillValue attribute of a floating point array as xarray writes it in Zarr v2, and so VirtualiZarr in its references:
   * the base64 text of the value as a little endian double. JSON has no NaN and infinity, and this also keeps the exact value.
   */
  bool base64DoubleToElement(const ordered_json &value, CDFType type, std::string &bytes) {
    if (!value.is_string() || (type != CDF_FLOAT && type != CDF_DOUBLE)) return false;
    std::string decoded;
    if (!CT::decodeBase64(value.get<std::string>(), decoded) || decoded.size() != sizeof(double)) return false;
    if (std::endian::native != std::endian::little) std::reverse(decoded.begin(), decoded.end());
    double number;
    memcpy(&number, decoded.data(), sizeof(double));
    return doubleToElement(number, type, bytes);
  }

  /* Numbers become int when they all fit, else long when they are all integers, else double */
  CDF::Attribute *jsonNumbersToAttribute(const std::string &name, const ordered_json &numbers) {
    bool anyFloat = false, allFitInt = true, allFitLong = true;
    for (const auto &number: numbers) {
      if (number.is_number_float()) {
        anyFloat = true;
      } else if (number.is_number_unsigned()) {
        const uint64_t value = number.get<uint64_t>();
        if (value > (uint64_t)std::numeric_limits<int32_t>::max()) allFitInt = false;
        if (value > (uint64_t)std::numeric_limits<int64_t>::max()) allFitLong = false;
      } else {
        const int64_t value = number.get<int64_t>();
        if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max()) allFitInt = false;
      }
    }
    if (anyFloat || !allFitLong) {
      std::vector<double> values;
      for (const auto &number: numbers) values.push_back(number.get<double>());
      return new CDF::Attribute(name.c_str(), CDF_DOUBLE, values.data(), values.size());
    }
    if (allFitInt) {
      std::vector<int> values;
      for (const auto &number: numbers) values.push_back((int)number.get<int64_t>());
      return new CDF::Attribute(name.c_str(), CDF_INT, values.data(), values.size());
    }
    std::vector<long> values;
    for (const auto &number: numbers) values.push_back((long)number.get<int64_t>());
    return new CDF::Attribute(name.c_str(), CDF_INT64, values.data(), values.size());
  }

  /* Returns nullptr for values that do not make an attribute: null and empty lists */
  CDF::Attribute *jsonToAttribute(const std::string &name, const ordered_json &value) {
    if (value.is_null()) return nullptr;
    if (value.is_string()) return new CDF::Attribute(name.c_str(), value.get<std::string>().c_str());
    if (value.is_boolean()) {
      const int number = value.get<bool>() ? 1 : 0;
      return new CDF::Attribute(name.c_str(), CDF_INT, &number, 1);
    }
    if (value.is_number()) return jsonNumbersToAttribute(name, ordered_json::array({value}));
    if (value.is_array()) {
      if (value.empty()) return nullptr;
      const bool allNumbers = std::all_of(value.begin(), value.end(), [](const ordered_json &item) { return item.is_number(); });
      if (allNumbers) return jsonNumbersToAttribute(name, value);
    }
    // Objects and lists of other things than numbers are kept as their JSON text
    return new CDF::Attribute(name.c_str(), value.dump().c_str());
  }

  void addAttributes(std::vector<CDF::Attribute *> &target, const ordered_json &attributes, const Kerchunk::Array *array) {
    if (!attributes.is_object()) return;
    for (const auto &item: attributes.items()) {
      const std::string &name = item.key();
      // What the writers of the references add for themselves
      if (name == "_ARRAY_DIMENSIONS" || name == "_NCProperties") continue;
      if (std::any_of(target.begin(), target.end(), [&name](CDF::Attribute *existing) { return existing->name == name; })) continue;
      CDF::Attribute *attribute = nullptr;
      // Like in NetCDF, the _FillValue has the type of the variable
      if (array != nullptr && name == "_FillValue" && array->kind == Kerchunk::Kind::Numeric && array->type != CDF_CHAR) {
        std::string bytes;
        if (jsonToElement(item.value(), array->type, bytes) || base64DoubleToElement(item.value(), array->type, bytes)) {
          attribute = new CDF::Attribute(name.c_str(), array->type, bytes.data(), 1);
        }
      }
      if (attribute == nullptr) attribute = jsonToAttribute(name, item.value());
      if (attribute != nullptr) target.push_back(attribute);
    }
  }

  /* Sets the type of the elements from a numpy data type like <f4, >i2, |S1, <U5 or |O */
  std::string parseDataType(const ordered_json &dtype, Kerchunk::Array &array) {
    if (!dtype.is_string()) return "data type [" + dtype.dump() + "] is not supported";
    const std::string text = dtype.get<std::string>();
    if (text.size() < 2) return "data type [" + text + "] is not supported";
    const char byteOrder = text[0], kind = text[1];
    const size_t size = strtoul(text.c_str() + 2, nullptr, 10);
    const bool littleEndianMachine = std::endian::native == std::endian::little;
    array.swapBytes = (byteOrder == '<' && !littleEndianMachine) || (byteOrder == '>' && littleEndianMachine);
    array.kind = Kerchunk::Kind::Numeric;
    array.elementSize = size;
    array.type = CDF_NONE;
    switch (kind) {
    case 'b':
      if (size == 1) array.type = CDF_UBYTE;
      break;
    case 'i':
      array.type = size == 1 ? CDF_BYTE : size == 2 ? CDF_SHORT : size == 4 ? CDF_INT : size == 8 ? CDF_INT64 : CDF_NONE;
      break;
    case 'u':
      array.type = size == 1 ? CDF_UBYTE : size == 2 ? CDF_USHORT : size == 4 ? CDF_UINT : size == 8 ? CDF_UINT64 : CDF_NONE;
      break;
    case 'f':
      array.type = size == 4 ? CDF_FLOAT : size == 8 ? CDF_DOUBLE : CDF_NONE;
      break;
    case 'M': // datetime64 and timedelta64, as their integer values
    case 'm':
      if (size == 8) array.type = CDF_INT64;
      break;
    case 'S':
      if (size == 1) {
        // The char of NetCDF
        array.type = CDF_CHAR;
      } else if (size > 1) {
        array.kind = Kerchunk::Kind::FixedBytes;
        array.type = CDF_STRING;
      }
      break;
    case 'U':
      if (size > 0) {
        array.kind = Kerchunk::Kind::FixedUnicode;
        array.elementSize = size * 4;
        array.type = CDF_STRING;
      }
      break;
    case 'O':
      array.kind = Kerchunk::Kind::VlenUtf8;
      array.elementSize = 0;
      array.type = CDF_STRING;
      break;
    }
    if (array.type == CDF_NONE) return "data type [" + text + "] is not supported";
    return "";
  }

  bool readSizes(const ordered_json &value, std::vector<size_t> &sizes) {
    if (!value.is_array()) return false;
    for (const auto &size: value) {
      if (!size.is_number_unsigned()) return false;
      sizes.push_back(size.get<size_t>());
    }
    return true;
  }

  bool hasFilter(const ordered_json &filters, const char *id) {
    if (!filters.is_array()) return false;
    return std::any_of(filters.begin(), filters.end(), [id](const ordered_json &filter) { return getOrNull(filter, "id") == id; });
  }

  /* Returns nullptr with the problem set when the array cannot be added as a variable */
  std::shared_ptr<Kerchunk::Array> parseArray(const std::string &key, const ordered_json &zarray, const ordered_json &attributes, std::string &problem) {
    auto array = std::make_shared<Kerchunk::Array>();
    array->key = key;
    if (!zarray.is_object()) {
      problem = ".zarray is not an object";
      return nullptr;
    }
    const auto &format = getOrNull(zarray, "zarr_format");
    if (!format.is_null() && format != 2) {
      problem = "zarr_format " + format.dump() + " is not supported";
      return nullptr;
    }
    if (!readSizes(getOrNull(zarray, "shape"), array->shape)) {
      problem = "shape is missing or invalid";
      return nullptr;
    }
    if (!readSizes(getOrNull(zarray, "chunks"), array->chunks) || array->chunks.size() != array->shape.size() ||
        std::any_of(array->chunks.begin(), array->chunks.end(), [](size_t size) { return size == 0; })) {
      problem = "chunks is missing or invalid";
      return nullptr;
    }
    // The number of elements of the array and of a chunk must fit in size_t
    for (const auto *sizes: {&array->shape, &array->chunks}) {
      size_t total = 1;
      for (const size_t size: *sizes) {
        if (size != 0 && total > std::numeric_limits<size_t>::max() / 64 / size) {
          problem = "the array is too large";
          return nullptr;
        }
        total *= std::max<size_t>(size, 1);
      }
    }
    const auto &order = getOrNull(zarray, "order");
    if (order == "F") {
      array->fortranOrder = true;
    } else if (!order.is_null() && order != "C") {
      problem = "order " + order.dump() + " is not supported";
      return nullptr;
    }
    const auto &separator = getOrNull(zarray, "dimension_separator");
    if (separator == "/") {
      array->separator = "/";
    } else if (!separator.is_null() && separator != ".") {
      problem = "dimension_separator " + separator.dump() + " is not supported";
      return nullptr;
    }
    const auto &filters = getOrNull(zarray, "filters");
    problem = parseDataType(getOrNull(zarray, "dtype"), *array);
    if (!problem.empty()) return nullptr;
    if (array->kind == Kerchunk::Kind::VlenUtf8 && !hasFilter(filters, Kerchunk::VLEN_UTF8)) {
      problem = "data type O is only supported with the vlen-utf8 filter";
      return nullptr;
    }
    // Signed integers marked with _Unsigned are read as unsigned, like the NetCDF reader does
    const auto &isUnsigned = getOrNull(attributes, "_Unsigned");
    if (array->kind == Kerchunk::Kind::Numeric && (isUnsigned == "true" || isUnsigned == true)) {
      if (array->type == CDF_BYTE) array->type = CDF_UBYTE;
      if (array->type == CDF_SHORT) array->type = CDF_USHORT;
      if (array->type == CDF_INT) array->type = CDF_UINT;
      if (array->type == CDF_INT64) array->type = CDF_UINT64;
    }

    // An array that cannot be decoded is still a variable, with its attributes: reading its data gives the reason
    array->unsupported = Kerchunk::getDecodeSteps(getOrNull(zarray, "compressor"), filters, array->decodeSteps);
    array->decodeSignature = getOrNull(zarray, "dtype").dump() + getOrNull(zarray, "chunks").dump() + getOrNull(zarray, "compressor").dump() + filters.dump();
    if (array->unsupported.empty() && array->kind != Kerchunk::Kind::VlenUtf8 && hasFilter(filters, Kerchunk::VLEN_UTF8)) {
      array->unsupported = "the vlen-utf8 filter is only supported with data type O";
    }

    // A chunk that is not there holds the fill value, and zeros when there is none: zarr, which kerchunk uses to put small
    // arrays in the reference file, does not write a chunk of only zeros then. Characters are zero like in NetCDF, whatever
    // the fill value: kerchunk writes a space for them, because it has to write something.
    const auto &fillValue = getOrNull(zarray, "fill_value");
    array->fillBytes = std::string(array->elementSize, 0);
    if (array->kind == Kerchunk::Kind::Numeric && array->type != CDF_CHAR && !fillValue.is_null()) {
      std::string bytes;
      if (jsonToElement(fillValue, array->type, bytes)) {
        array->fillBytes = bytes;
        array->hasFillValue = true;
      }
    }
    return array;
  }

  /* The group of an array, like "group/subgroup/", or empty for the root group */
  std::string getGroupPrefix(const std::string &key) {
    const auto slash = key.rfind('/');
    return slash == std::string::npos ? "" : key.substr(0, slash + 1);
  }

  /**
   * The names of the dimensions of an array: the _ARRAY_DIMENSIONS that kerchunk, VirtualiZarr and xarray write. Arrays without
   * them get dimensions named like the NetCDF library names them.
   */
  std::vector<std::string> getDimensionNames(const Kerchunk::Array &array, const ordered_json &attributes) {
    const size_t numDims = array.shape.size();
    std::vector<std::string> names;
    const auto &arrayDimensions = getOrNull(attributes, "_ARRAY_DIMENSIONS");
    if (arrayDimensions.is_array() && arrayDimensions.size() == numDims) {
      for (const auto &name: arrayDimensions) {
        if (!name.is_string() || name.get<std::string>().empty()) break;
        names.push_back(name.get<std::string>());
      }
      if (names.size() == numDims) return names;
      names.clear();
    }
    for (size_t dim = 0; dim < numDims; dim++) names.push_back("_Anonymous_Dim_" + std::to_string(array.shape[dim]));
    return names;
  }

  /**
   * Finds or makes the dimension for a name. Like in NetCDF, a name in a group refers to the dimension of the group, or else
   * to the dimension with that name and length of the nearest parent group. Dimensions in groups are named with the path of
   * the group, like the NetCDF reader names them.
   *
   * When the name is taken by a dimension of another length, the dimension is named after its length as well. Kerchunk
   * writes that for the characters of strings: char name(name, length) gets the dimensions [name, name].
   */
  CDF::Dimension *getDimension(CDFObject *cdfObject, const std::string &arrayKey, const std::string &name, size_t length) {
    const std::string groupPrefix = getGroupPrefix(arrayKey);
    std::string ownName = groupPrefix + name;
    CDF::Dimension *dimension = cdfObject->getDimensionNE(ownName.c_str());
    if (dimension != nullptr && dimension->getSize() == length) return dimension;
    if (dimension == nullptr) {
      std::string prefix = groupPrefix;
      while (!prefix.empty()) {
        prefix.pop_back();
        prefix = getGroupPrefix(prefix);
        CDF::Dimension *parentDimension = cdfObject->getDimensionNE((prefix + name).c_str());
        if (parentDimension != nullptr && parentDimension->getSize() == length) return parentDimension;
      }
    } else {
      ownName += "_" + std::to_string(length);
      dimension = cdfObject->getDimensionNE(ownName.c_str());
      if (dimension != nullptr && dimension->getSize() == length) return dimension;
    }
    dimension = new CDF::Dimension(ownName, length);
    dimension->id = (int)cdfObject->dimensions.size();
    cdfObject->dimensions.push_back(dimension);
    return dimension;
  }

  /* The key of a chunk, from its number in every dimension */
  std::string getChunkKey(const Kerchunk::Array &array, const std::vector<size_t> &chunk) {
    std::string key = array.key + "/";
    // An array without dimensions has one chunk
    if (chunk.empty()) key += "0";
    for (size_t dim = 0; dim < chunk.size(); dim++) {
      if (dim > 0) key += array.separator;
      key += std::to_string(chunk[dim]);
    }
    return key;
  }

  /** The part of one chunk that is read: per dimension, the selected indices that fall in this chunk */
  struct ChunkPart {
    std::string key;
    std::vector<size_t> firstOut;     // The index in the output of the first selected index in this chunk
    std::vector<size_t> numOut;       // The number of selected indices in this chunk
    std::vector<size_t> firstInChunk; // The position in the chunk of the first selected index
  };

  /**
   * Calls copy(chunkElement, outElement, count) for every run of selected elements of a chunk part that lies contiguous both
   * in the chunk and in the output.
   */
  template <typename Copy>
  void forEachRun(const ChunkPart &part, const std::vector<size_t> &outStrides, const std::vector<size_t> &chunkStrides, const std::vector<ptrdiff_t> &stride, Copy copy) {
    const size_t numDims = part.numOut.size();
    if (numDims == 0) {
      copy(0, 0, 1);
      return;
    }
    const size_t last = numDims - 1;
    const bool contiguous = stride[last] == 1 && chunkStrides[last] == 1;
    std::vector<size_t> counter(numDims, 0);
    while (true) {
      size_t chunkElement = part.firstInChunk[last] * chunkStrides[last], outElement = part.firstOut[last];
      for (size_t dim = 0; dim < last; dim++) {
        chunkElement += (part.firstInChunk[dim] + counter[dim] * stride[dim]) * chunkStrides[dim];
        outElement += (part.firstOut[dim] + counter[dim]) * outStrides[dim];
      }
      if (contiguous) {
        copy(chunkElement, outElement, part.numOut[last]);
      } else {
        for (size_t index = 0; index < part.numOut[last]; index++) {
          copy(chunkElement + index * stride[last] * chunkStrides[last], outElement + index, 1);
        }
      }
      ptrdiff_t dim = (ptrdiff_t)last - 1;
      while (dim >= 0) {
        if (++counter[dim] < part.numOut[dim]) break;
        counter[dim] = 0;
        dim--;
      }
      if (dim < 0) break;
    }
  }

  void swapBytes(std::string &data, size_t elementSize) {
    if (elementSize <= 1) return;
    for (size_t position = 0; position + elementSize <= data.size(); position += elementSize) {
      std::reverse(data.begin() + position, data.begin() + position + elementSize);
    }
  }

  void appendUtf8(std::string &text, uint32_t codePoint) {
    if (codePoint < 0x80) {
      text += (char)codePoint;
    } else if (codePoint < 0x800) {
      text += (char)(0xC0 | (codePoint >> 6));
      text += (char)(0x80 | (codePoint & 0x3F));
    } else if (codePoint < 0x10000) {
      text += (char)(0xE0 | (codePoint >> 12));
      text += (char)(0x80 | ((codePoint >> 6) & 0x3F));
      text += (char)(0x80 | (codePoint & 0x3F));
    } else {
      text += (char)(0xF0 | ((codePoint >> 18) & 0x07));
      text += (char)(0x80 | ((codePoint >> 12) & 0x3F));
      text += (char)(0x80 | ((codePoint >> 6) & 0x3F));
      text += (char)(0x80 | (codePoint & 0x3F));
    }
  }

  /* A string element of fixed size (dtype S or U) as UTF-8, without the zero padding */
  std::string fixedElementToString(const Kerchunk::Array &array, const char *element) {
    if (array.kind == Kerchunk::Kind::FixedBytes) return std::string(element, strnlen(element, array.elementSize));
    std::string text;
    for (size_t position = 0; position < array.elementSize; position += 4) {
      unsigned char bytes[4];
      memcpy(bytes, element + position, 4);
      if (array.swapBytes) std::reverse(bytes, bytes + 4);
      const uint32_t codePoint = std::endian::native == std::endian::little ? (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24)
                                                                            : (uint32_t)bytes[3] | ((uint32_t)bytes[2] << 8) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[0] << 24);
      if (codePoint == 0) break;
      appendUtf8(text, codePoint);
    }
    return text;
  }

  /**
   * The parts of chunks that hold the selection of an array: per dimension the chunks that hold selected indices, and then
   * all combinations of these.
   */
  std::vector<ChunkPart> getChunkParts(const Kerchunk::Array &array, const std::vector<size_t> &start, const std::vector<size_t> &count, const std::vector<ptrdiff_t> &stride) {
    const size_t numDims = array.shape.size();

    // Per dimension, the chunks that hold selected indices
    struct Span {
      size_t chunk, firstOut, numOut, firstInChunk;
    };
    std::vector<std::vector<Span>> spans(numDims);
    for (size_t dim = 0; dim < numDims; dim++) {
      const size_t chunkSize = array.chunks[dim];
      size_t index = 0;
      while (index < count[dim]) {
        const size_t position = start[dim] + index * stride[dim];
        const size_t chunk = position / chunkSize;
        const size_t chunkEnd = std::min((chunk + 1) * chunkSize, array.shape[dim]);
        const size_t lastIndex = std::min(count[dim] - 1, (chunkEnd - 1 - start[dim]) / stride[dim]);
        spans[dim].push_back({chunk, index, lastIndex - index + 1, position - chunk * chunkSize});
        index = lastIndex + 1;
      }
    }

    // All combinations of the spans of the dimensions
    std::vector<ChunkPart> parts;
    std::vector<size_t> combination(numDims, 0);
    while (true) {
      ChunkPart part;
      std::vector<size_t> chunk;
      for (size_t dim = 0; dim < numDims; dim++) {
        const Span &span = spans[dim][combination[dim]];
        chunk.push_back(span.chunk);
        part.firstOut.push_back(span.firstOut);
        part.numOut.push_back(span.numOut);
        part.firstInChunk.push_back(span.firstInChunk);
      }
      part.key = getChunkKey(array, chunk);
      parts.push_back(std::move(part));
      ptrdiff_t dim = (ptrdiff_t)numDims - 1;
      while (dim >= 0) {
        if (++combination[dim] < spans[dim].size()) break;
        combination[dim] = 0;
        dim--;
      }
      if (dim < 0) break;
    }

    return parts;
  }

  /**
   * Reads the selection of an array: numbers into numbers (elementSize bytes each, in the byte order of this machine), or
   * strings into strings. The chunks that are not in the reference file itself are read together, see ObjectStore::readByteRanges.
   * @return 0 on success, otherwise nonzero with the error logged
   */
  int readSelection(const Kerchunk::References &references, const Kerchunk::Array &array, const std::vector<size_t> &start, const std::vector<size_t> &count, const std::vector<ptrdiff_t> &stride,
                    char *numbers, std::vector<std::string> *strings) {
    const size_t numDims = array.shape.size();
    std::vector<ChunkPart> parts = getChunkParts(array, start, count, stride);

    std::vector<size_t> outStrides(numDims, 1), chunkStrides(numDims, 1);
    for (ptrdiff_t dim = (ptrdiff_t)numDims - 2; dim >= 0; dim--) outStrides[dim] = outStrides[dim + 1] * count[dim + 1];
    // In a chunk the last dimension varies fastest, or the first one in Fortran order
    size_t chunkStride = 1;
    for (size_t stored = numDims; stored > 0; stored--) {
      const size_t dim = array.fortranOrder ? numDims - stored : stored - 1;
      chunkStrides[dim] = chunkStride;
      chunkStride *= array.chunks[dim];
    }
    size_t chunkElements = 1;
    for (size_t size: array.chunks) chunkElements *= size;
    const size_t chunkBytes = chunkElements * array.elementSize;
    const size_t elementSize = array.elementSize;
    // Fixed size strings are first read as their bytes
    std::string fixedStrings;
    char *output = numbers;
    if (array.kind == Kerchunk::Kind::FixedBytes || array.kind == Kerchunk::Kind::FixedUnicode) {
      fixedStrings.resize(strings->size() * elementSize);
      output = fixedStrings.data();
    }

    std::string error;
    // Decodes a chunk as it is stored: decompressed, and numbers in the byte order of this machine. Returns false with the error set.
    auto decode = [&](const ChunkPart &part, std::string &data) {
      const std::string decodeError = Kerchunk::decodeChunk(array.decodeSteps, data, chunkBytes);
      if (!decodeError.empty()) {
        error = "chunk " + part.key + ": " + decodeError;
        return false;
      }
      if (array.kind == Kerchunk::Kind::VlenUtf8) return true;
      if (data.size() != chunkBytes) {
        error = "chunk " + part.key + " has " + std::to_string(data.size()) + " bytes instead of " + std::to_string(chunkBytes);
        return false;
      }
      if (array.swapBytes && array.kind == Kerchunk::Kind::Numeric) swapBytes(data, elementSize);
      return true;
    };
    // Copies the selected elements of a decoded chunk to the output
    auto copySelected = [&](const ChunkPart &part, const std::string &data) {
      if (array.kind == Kerchunk::Kind::VlenUtf8) {
        std::vector<std::string> elements;
        const std::string vlenError = Kerchunk::decodeVlenUtf8(data, elements);
        if (!vlenError.empty() || elements.size() != chunkElements) {
          error = "chunk " + part.key + ": " + (vlenError.empty() ? "it does not have one string per element" : vlenError);
          return;
        }
        forEachRun(part, outStrides, chunkStrides, stride, [&](size_t chunkElement, size_t outElement, size_t numElements) {
          for (size_t index = 0; index < numElements; index++) (*strings)[outElement + index] = elements[chunkElement + index];
        });
        return;
      }
      forEachRun(part, outStrides, chunkStrides, stride, [&](size_t chunkElement, size_t outElement, size_t numElements) {
        memcpy(output + outElement * elementSize, data.data() + chunkElement * elementSize, numElements * elementSize);
      });
    };

    // Chunks that were read before, also for another variable or through another reference file, are not fetched again
    Kerchunk::ChunkCache &cache = Kerchunk::getChunkCache();
    std::vector<ObjectStore::ByteRange> ranges;
    std::vector<size_t> partsOfRanges;
    std::vector<std::string> cacheKeys;
    size_t numInline = 0, numMissing = 0, numCached = 0;
    for (size_t index = 0; index < parts.size() && error.empty(); index++) {
      ChunkPart &part = parts[index];
      // VirtualiZarr writes the one chunk of an array without dimensions without its number
      if (numDims == 0 && references.chunks.count(part.key) == 0 && references.inlineChunks.count(part.key) == 0) part.key = array.key + "/";
      const auto reference = references.chunks.find(part.key);
      if (reference != references.chunks.end()) {
        const Kerchunk::ReferencedFile &file = references.files[reference->second.file];
        const Kerchunk::ChunkReference &chunk = reference->second;
        std::string cacheKey = array.decodeSignature + "\n" + file.url + "\n" + std::to_string(chunk.offset) + "\n" + std::to_string(chunk.length);
        if (const auto cached = cache.get(cacheKey)) {
          copySelected(part, *cached);
          numCached++;
          continue;
        }
        ranges.push_back({file.url, chunk.offset, chunk.length, file.s3Region});
        partsOfRanges.push_back(index);
        cacheKeys.push_back(std::move(cacheKey));
        continue;
      }
      auto inlineChunk = references.inlineChunks.find(part.key);
      if (inlineChunk != references.inlineChunks.end()) {
        // Already in memory, and small: not cached
        std::string data = inlineChunk->second; // A copy: the chunk may be read again
        if (decode(part, data)) copySelected(part, data);
        numInline++;
        continue;
      }
      // A chunk that is not there has the fill value everywhere; strings are left empty
      numMissing++;
      if (array.kind == Kerchunk::Kind::VlenUtf8) continue;
      forEachRun(part, outStrides, chunkStrides, stride, [&](size_t, size_t outElement, size_t numElements) {
        for (size_t element = 0; element < numElements; element++) memcpy(output + (outElement + element) * elementSize, array.fillBytes.data(), elementSize);
      });
    }

    int status = 0;
    if (error.empty() && !ranges.empty()) {
      status = ObjectStore::readByteRanges(ranges, [&](size_t index, std::string &data) {
        const ChunkPart &part = parts[partsOfRanges[index]];
        if (!error.empty() || !decode(part, data)) return;
        copySelected(part, data);
        cache.put(cacheKeys[index], std::move(data));
      });
    }
    if (status != 0 || !error.empty()) {
      return Kerchunk::logProblem(references.location, "variable [" + array.key + "] cannot be read" + (error.empty() ? "" : ": " + error));
    }

    if (!fixedStrings.empty()) {
      for (size_t index = 0; index < strings->size(); index++) (*strings)[index] = fixedElementToString(array, fixedStrings.data() + index * elementSize);
    }
    if (CCDFKERCHUNKIO_DEBUG) {
      CDBDebug("Read [%s]: %lu chunks read, %lu from the cache, %lu in the reference file, %lu not there", array.key.c_str(), ranges.size(), numCached, numInline, numMissing);
    }
    return 0;
  }

} // namespace

bool CDFKerchunkReader::isKerchunkLocation(const std::string &location) { return Kerchunk::isKerchunkLocation(location); }

CDFKerchunkReader::CDFKerchunkReader() : CDFReader() {}

CDFKerchunkReader::~CDFKerchunkReader() { close(); }

int CDFKerchunkReader::close() { return 0; }

int CDFKerchunkReader::open(const char *fileName) {
  if (cdfObject == nullptr) {
    CDBError("No CDFObject defined, use CDFObject::attachCDFReader(CDFKerchunkReader*)");
    return 1;
  }
  this->fileName = fileName;
  arrays.clear();
  coordinatesAreFetched = false;
  references = std::make_unique<Kerchunk::References>();
  if (Kerchunk::readReferences(fileName, *references) != 0) {
    references.reset();
    return 1;
  }
  const auto &metadata = references->metadata;
  const auto getMetadata = [&metadata](const std::string &key) -> const ordered_json & {
    static const ordered_json null;
    const auto found = metadata.find(key);
    return found == metadata.end() ? null : found->second;
  };

  addAttributes(cdfObject->attributes, getMetadata(".zattrs"), nullptr);

  // First the arrays and their dimensions, so that it is known which variables are dimensions
  struct Pending {
    std::shared_ptr<Kerchunk::Array> array;
    std::vector<CDF::Dimension *> dimensions;
    const ordered_json *attributes;
  };
  // The arrays of a group before those of its subgroups, so that the dimensions of parent groups are known
  static const std::string arraySuffix = "/.zarray";
  std::vector<std::string> keys;
  for (const auto &item: metadata) {
    if (CT::endsWith(item.first, arraySuffix)) keys.push_back(item.first);
  }
  std::stable_sort(keys.begin(), keys.end(), [](const std::string &a, const std::string &b) { return std::count(a.begin(), a.end(), '/') < std::count(b.begin(), b.end(), '/'); });

  std::vector<Pending> pending;
  for (const auto &key: keys) {
    const std::string path = key.substr(0, key.size() - arraySuffix.size());
    const ordered_json &attributes = getMetadata(path + "/.zattrs");
    std::string problem;
    auto array = parseArray(path, getMetadata(key), attributes, problem);
    if (array == nullptr) {
      CDBWarning("Skipping array [%s] in kerchunk references [%s]: %s", path.c_str(), fileName, problem.c_str());
      continue;
    }
    const auto names = getDimensionNames(*array, attributes);
    Pending entry = {array, {}, &attributes};
    for (size_t dim = 0; dim < names.size(); dim++) entry.dimensions.push_back(getDimension(cdfObject, path, names[dim], array->shape[dim]));
    pending.push_back(entry);
  }

  for (auto &entry: pending) {
    Kerchunk::Array &array = *entry.array;
    const std::string &name = array.key;
    if (cdfObject->getVariableNE(name.c_str()) != nullptr) continue;
    CDF::Variable *variable = new CDF::Variable();
    variable->setName(name);
    variable->dimensionlinks = entry.dimensions;
    addAttributes(variable->attributes, *entry.attributes, &array);
    variable->isDimension = cdfObject->getDimensionNE(name.c_str()) != nullptr;
    // Like xarray, the fill_value of the array is the _FillValue when there is no _FillValue attribute. Kerchunk moves the
    // _FillValue of a NetCDF variable there.
    if (array.hasFillValue && variable->getAttributeNE("_FillValue") == nullptr) {
      variable->attributes.push_back(new CDF::Attribute("_FillValue", array.type, array.fillBytes.data(), 1));
    }
    CDFType type = array.type;
    if (type == CDF_CHAR && entry.dimensions.size() == 2) {
      // Like the NetCDF reader: a char array char(strings, length) that is a coordinate variable, or that xarray wrote for
      // strings, is read as a string variable with one dimension
      const bool isStringCoordinateVariable = variable->isDimension && entry.dimensions[0]->name == name;
      if (entry.dimensions[1]->name == "maxStrlen64" || isStringCoordinateVariable) {
        variable->dimensionlinks.pop_back();
        variable->isString(true);
        array.charsAsStrings = true;
        type = CDF_STRING;
      }
    }
    variable->setType(type);
    variable->nativeType = type;
    variable->id = (int)cdfObject->variables.size();
    variable->setParentCDFObject(cdfObject);
    // It is essential that the variable knows which reader can be used to read the data
    variable->setCDFReaderPointer((void *)this);
    cdfObject->variables.push_back(variable);
    arrays[name] = entry.array;
  }

  if (CCDFKERCHUNKIO_DEBUG) {
    CDBDebug("Opened kerchunk references [%s]: %lu variables, %lu dimensions, %lu chunks in %lu files, %lu chunks in the reference file", fileName, cdfObject->variables.size(),
             cdfObject->dimensions.size(), references->chunks.size(), references->files.size(), references->inlineChunks.size());
  }
  return 0;
}

void CDFKerchunkReader::fetchCoordinates() {
  // Coordinate variables are small; what is larger is left to be read when it is asked for
  static const uint64_t MAX_BYTES_PER_VARIABLE = 1024 * 1024, MAX_BYTES = 8 * 1024 * 1024;
  coordinatesAreFetched = true;
  std::vector<ObjectStore::ByteRange> ranges;
  std::vector<std::string> keys;
  uint64_t total = 0;
  for (auto variable: cdfObject->variables) {
    const auto found = arrays.find(variable->name);
    if (!variable->isDimension || found == arrays.end()) continue;
    const Kerchunk::Array &array = *found->second;
    bool oneChunk = array.unsupported.empty();
    for (size_t dim = 0; dim < array.shape.size(); dim++) oneChunk = oneChunk && array.chunks[dim] >= array.shape[dim];
    if (!oneChunk) continue;
    const std::string key = getChunkKey(array, std::vector<size_t>(array.shape.size(), 0));
    const auto reference = references->chunks.find(key);
    if (reference == references->chunks.end() || reference->second.length == 0 || reference->second.length > MAX_BYTES_PER_VARIABLE || total + reference->second.length > MAX_BYTES) continue;
    const Kerchunk::ReferencedFile &file = references->files[reference->second.file];
    ranges.push_back({file.url, reference->second.offset, reference->second.length, file.s3Region});
    keys.push_back(key);
    total += reference->second.length;
  }
  // With one there is nothing to gain: it is read when it is asked for
  if (ranges.size() < 2) return;
  std::vector<std::string> chunks(ranges.size());
  if (ObjectStore::readByteRanges(ranges, [&chunks](size_t index, std::string &data) { chunks[index].swap(data); }) != 0) {
    // Not fatal here: reading the variable itself gives the error
    return;
  }
  // From now on these chunks are in memory, like the chunks that are in the reference file
  for (size_t index = 0; index < keys.size(); index++) {
    references->chunks.erase(keys[index]);
    references->inlineChunks[keys[index]] = std::move(chunks[index]);
  }
}

int CDFKerchunkReader::_readVariableData(CDF::Variable *var, CDFType type) { return _readVariableData(var, type, nullptr, nullptr, nullptr); }

int CDFKerchunkReader::_readVariableData(CDF::Variable *var, CDFType type, size_t *start, size_t *count, ptrdiff_t *stride) {
  const auto found = arrays.find(var->name);
  if (found == arrays.end() || references == nullptr) {
    return Kerchunk::logProblem(fileName, "variable [" + var->name + "] is not an array in the references");
  }
  const Kerchunk::Array &array = *found->second;
  if (!array.unsupported.empty()) {
    return Kerchunk::logProblem(fileName, "variable [" + var->name + "] cannot be read: " + array.unsupported);
  }
  const bool isStringVariable = array.type == CDF_STRING || array.charsAsStrings;
  if (isStringVariable != (type == CDF_STRING)) {
    CDBError("Unable to read variable [%s] of type %s as %s", var->name.c_str(), CDF::getCDFDataTypeName(isStringVariable ? CDF_STRING : array.type).c_str(), CDF::getCDFDataTypeName(type).c_str());
    return 1;
  }

  // The dimensions of the variable: for characters that are read as strings, all but the last one of the array
  const size_t numDims = array.shape.size();
  const size_t numVariableDims = array.charsAsStrings ? numDims - 1 : numDims;
  std::vector<size_t> selectionStart(numDims, 0), selectionCount(array.shape);
  std::vector<ptrdiff_t> selectionStride(numDims, 1);
  if (start != nullptr && count != nullptr && stride != nullptr) {
    for (size_t dim = 0; dim < numVariableDims; dim++) {
      selectionStart[dim] = start[dim];
      selectionCount[dim] = count[dim];
      selectionStride[dim] = stride[dim];
      const bool valid = stride[dim] >= 1 && start[dim] <= array.shape[dim] && (count[dim] == 0 || (count[dim] - 1 <= (array.shape[dim] - 1 - start[dim]) / (size_t)stride[dim] && start[dim] < array.shape[dim]));
      if (!valid) {
        CDBError("Start, count and stride are out of bounds for dim nr [%lu] of variable [%s]: start[%lu], count[%lu], stride[%td], size[%lu]", dim, var->name.c_str(), start[dim], count[dim],
                 stride[dim], array.shape[dim]);
        return 1;
      }
    }
  }
  size_t total = 1;
  for (size_t dim = 0; dim < numVariableDims; dim++) total *= selectionCount[dim];

  var->freeData();
  var->setSize(total);
  var->setType(type);
  if (total == 0) return 0;

  if (var->isDimension && !coordinatesAreFetched) fetchCoordinates();

  int status = 0;
  if (isStringVariable) {
    std::vector<std::string> strings(total);
    if (array.charsAsStrings) {
      const size_t length = array.shape[numDims - 1];
      std::string characters(total * length, 0);
      status = length == 0 ? 0 : readSelection(*references, array, selectionStart, selectionCount, selectionStride, characters.data(), nullptr);
      for (size_t index = 0; index < total && status == 0; index++) strings[index] = std::string(characters.data() + index * length, strnlen(characters.data() + index * length, length));
    } else {
      status = readSelection(*references, array, selectionStart, selectionCount, selectionStride, nullptr, &strings);
    }
    if (status == 0) {
      CDF::allocateData(CDF_STRING, &var->data, total);
      for (size_t index = 0; index < total; index++) {
        char *text = (char *)malloc(strings[index].size() + 1);
        memcpy(text, strings[index].c_str(), strings[index].size() + 1);
        ((char **)var->data)[index] = text;
      }
    }
  } else {
    void *data = nullptr;
    CDF::allocateData(array.type, &data, total);
    status = readSelection(*references, array, selectionStart, selectionCount, selectionStride, (char *)data, nullptr);
    if (status == 0 && type != array.type) {
      CDF::allocateData(type, &var->data, total);
      CDFCopyData(var->data, type, data, array.type, 0, 0, total);
      CDF::freeData(&data);
    } else if (status == 0) {
      var->data = data;
    } else {
      CDF::freeData(&data);
    }
  }
  if (status != 0) {
    var->setSize(0);
    return 1;
  }
  return 0;
}
