/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Writes a kerchunk reference file for a NetCDF file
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

#include "KerchunkWriter.h"
#include "KerchunkCodecs.h"
#include "KerchunkReferences.h"
#include "objectstore/BufferedFile.h"
#include "objectstore/ByteRangeReader.h"
#include "objectstore/Hdf5BufferedFileDriver.h"
#include "CDebugger.h"
#include "json.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <hdf5.h>
#include <map>
#include <set>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace Kerchunk {
  namespace {
    using nlohmann::ordered_json;

    /* The filters of HDF5 that are not in the headers of HDF5 itself, by their registered id */
    const H5Z_filter_t FILTER_BLOSC = 32001, FILTER_ZSTD = 32015;

    /* The name that the NetCDF library gives the dataset of a variable that has the name of a dimension it is not the coordinate of */
    const std::string NON_COORDINATE_PREFIX = "_nc4_non_coord_";

    /* The NAME attribute of the dataset of a dimension that has no coordinate variable starts with this */
    const std::string DIMENSION_WITHOUT_VARIABLE = "This is a netCDF dimension but not a netCDF variable.";

    /*
     * The attributes of HDF5 that the NetCDF library does not show: it keeps its own administration in them, like the
     * dimensions of a variable. The dimensions of the variable are written to the references under the last name.
     */
    const char *const HIDDEN_ATTRIBUTES[] = {"CLASS", "DIMENSION_LIST", "NAME", "REFERENCE_LIST", "_NCProperties", "_nc3_strict", "_Netcdf4Coordinates", "_Netcdf4Dimid", "_ARRAY_DIMENSIONS"};

    const size_t NONE = SIZE_MAX;

    struct Chunk {
      std::vector<size_t> index;       // The position of the chunk in the grid of chunks
      uint64_t offset = 0, length = 0; // Where the chunk is in the NetCDF file
      bool isInline = false;           // The chunk goes in the reference file itself
      std::string data;                // The chunk as it is stored, for inline chunks
      bool operator<(const Chunk &other) const { return index < other.index; }
    };

    /* How a variable of a NetCDF4 file is in the HDF5 file */
    struct Hdf5Dataset {
      std::string path;                       // Of the dataset in the file
      std::vector<hsize_t> extent, maxExtent; // The size of the dataset, which can be smaller than the unlimited dimensions
      bool isScale = false;                   // CLASS says it is a dimension scale: the dataset of a dimension
      std::string scaleName;                  // NAME
      long long dimensionId = -1;             // _Netcdf4Dimid: the number of the dimension that this dataset is of
      bool hasCoordinates = false;
      std::vector<long long> coordinates; // _Netcdf4Coordinates: the numbers of the dimensions of the variable
      bool hasScales = false;
      std::vector<std::string> scales; // DIMENSION_LIST: per dimension the dataset of that dimension, or empty
      size_t ownDimension = NONE;      // The dimension that this dataset is of
      std::vector<size_t> dimensions;  // Indices in the dimensions of the file
    };

    struct Variable {
      std::string group, name; // The group is empty or like "group/subgroup/"
      char kind = 0;           // Of the numpy data type: i, u, f, S, or O for strings of any length
      size_t elementSize = 0;
      std::vector<size_t> shape, chunks;
      std::string dimensions; // The names of the dimensions, as a JSON list
      std::string attributes; // The members of .zattrs, as JSON without the braces
      bool hasFillValueAttribute = false;
      ordered_json fillValue; // null without a fill value
      std::string dataType;   // The numpy data type, like <f4
      ordered_json filters;   // null without filters
      std::vector<Chunk> chunkList;
      Hdf5Dataset hdf5;              // NetCDF4
      bool isRecordVariable = false; // NetCDF3
      uint64_t classicBegin = 0;     // NetCDF3: where its data starts
      std::string getKey() const { return group + name; }
    };

    struct Group {
      std::string key;                         // Empty or like "group/subgroup/"
      std::string attributes;                  // The members of .zattrs, as JSON without the braces
      std::vector<size_t> children, variables; // Indices in the groups and variables of the file
    };

    struct File {
      std::vector<Group> groups;
      std::vector<Variable> variables;
    };

    /* Text as a JSON string. What is not UTF-8 is replaced, like kerchunk does. */
    std::string toJsonText(const std::string &text) { return ordered_json(text).dump(-1, ' ', false, ordered_json::error_handler_t::replace); }

    /*
     * A float or double as the shortest number that reads back as the same value. In the attributes, NaN and infinity are
     * written as Python and kerchunk write them: NaN, Infinity and -Infinity. That is not JSON, but it is what readers of
     * kerchunk references expect.
     */
    template <typename Real> std::string toNumberText(Real value) {
      if (std::isnan(value)) return "NaN";
      if (std::isinf(value)) return value > 0 ? "Infinity" : "-Infinity";
      char text[64];
      const auto result = std::to_chars(text, text + sizeof(text), value);
      std::string number(text, result.ptr);
      // Keep it a real number for readers that give whole numbers an integer type
      if (number.find_first_of(".e") == std::string::npos) number += ".0";
      return number;
    }

    /* A float or double as the fill_value of a .zarray: a number, or the text that Zarr uses for NaN and infinity */
    template <typename Real> ordered_json toFillValue(Real value) {
      const std::string text = toNumberText(value);
      if (!std::isfinite(value)) return text;
      return ordered_json::parse(text);
    }

    std::string toJsonValue(const std::vector<std::string> &values) {
      if (values.size() == 1) return values[0];
      std::string list = "[";
      for (size_t index = 0; index < values.size(); index++) list += (index == 0 ? "" : ",") + values[index];
      return list + "]";
    }

    /* Numbers as a JSON value like kerchunk writes them: one number as a number, more as a list. The first is also given as a fill value. */
    template <typename Number> std::string toJsonNumbers(const std::vector<Number> &numbers, ordered_json &first) {
      std::vector<std::string> values;
      for (const Number number: numbers) {
        if constexpr (std::is_floating_point_v<Number>) {
          values.push_back(toNumberText(number));
        } else {
          values.push_back(std::to_string(number));
        }
      }
      if (!numbers.empty()) {
        if constexpr (std::is_floating_point_v<Number>) {
          first = toFillValue(numbers[0]);
        } else {
          first = numbers[0];
        }
      }
      return toJsonValue(values);
    }

    std::string encodeBase64(const std::string &data) {
      static const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
      std::string encoded;
      encoded.reserve((data.size() + 2) / 3 * 4);
      for (size_t position = 0; position < data.size(); position += 3) {
        const size_t available = std::min<size_t>(3, data.size() - position);
        uint32_t bits = 0;
        for (size_t byte = 0; byte < 3; byte++) bits = (bits << 8) | (byte < available ? (unsigned char)data[position + byte] : 0);
        encoded += alphabet[(bits >> 18) & 63];
        encoded += alphabet[(bits >> 12) & 63];
        encoded += available > 1 ? alphabet[(bits >> 6) & 63] : '=';
        encoded += available > 2 ? alphabet[bits & 63] : '=';
      }
      return encoded;
    }

    std::string getDataType(const Variable &variable, bool bigEndian) {
      if (variable.kind == 'O') return "|O";
      return std::string(variable.elementSize == 1 ? "|" : bigEndian ? ">" : "<") + variable.kind + std::to_string(variable.elementSize);
    }

    size_t getNumElements(const Variable &variable) {
      size_t total = 1;
      for (const size_t length: variable.shape) total *= length;
      return total;
    }

    /* The number of chunks that a variable has when all are there */
    size_t getNumChunks(const Variable &variable) {
      size_t total = 1;
      for (size_t dim = 0; dim < variable.shape.size(); dim++) total *= (variable.shape[dim] + variable.chunks[dim] - 1) / variable.chunks[dim];
      return total;
    }

    /* One chunk for the whole variable. A dimension without elements still needs a chunk size. */
    void setOneChunk(Variable &variable) {
      variable.chunks.clear();
      for (const size_t length: variable.shape) variable.chunks.push_back(std::max<size_t>(length, 1));
    }

    /* True for the _FillValue of a variable: an attribute of that name with numbers of the type of the variable */
    bool isFillValueOf(const Variable *variable, const std::string &name, char kind, size_t size, size_t count) {
      return variable != nullptr && name == "_FillValue" && count > 0 && kind == variable->kind && size == variable->elementSize;
    }

    /*
     * Adds an attribute to the members of .zattrs. The _FillValue of a variable becomes the fill_value of the array and is not
     * an attribute, like kerchunk does: readers such as xarray and adaguc-server make the _FillValue from the fill_value.
     */
    void addAttribute(const std::string &name, const std::string &value, const ordered_json &first, bool isFillValue, Variable *variable, std::string &members) {
      if (isFillValue) {
        variable->fillValue = first;
        variable->hasFillValueAttribute = true;
        return;
      }
      members += (members.empty() ? "" : ",") + toJsonText(name) + ":" + value;
    }

    void appendUint32(std::string &data, uint32_t value) {
      for (int byte = 0; byte < 4; byte++) data += (char)((value >> (8 * byte)) & 0xff);
    }

    /* Strings as a chunk with the vlen-utf8 filter of numcodecs */
    std::string encodeStrings(const std::vector<std::string> &strings) {
      std::string data;
      appendUint32(data, (uint32_t)strings.size());
      for (const auto &text: strings) {
        appendUint32(data, (uint32_t)text.size());
        data += text;
      }
      return data;
    }

    std::string toJsonList(const std::vector<std::string> &names) { return ordered_json(names).dump(-1, ' ', false, ordered_json::error_handler_t::replace); }

    /*******************************************************************************************************************
     * NetCDF4: read with the HDF5 library
     *******************************************************************************************************************/

    /* Closes an identifier of HDF5 when it goes out of scope */
    struct Hdf5Id {
      hid_t id;
      herr_t (*close)(hid_t);
      Hdf5Id(hid_t id, herr_t (*close)(hid_t)) : id(id), close(close) {}
      ~Hdf5Id() {
        if (id >= 0) close(id);
      }
      Hdf5Id(const Hdf5Id &) = delete;
      Hdf5Id &operator=(const Hdf5Id &) = delete;
      operator hid_t() const { return id; }
    };

    /* Turns off the error messages that HDF5 prints, and puts them back when it goes out of scope */
    struct Hdf5ErrorsOff {
      H5E_auto2_t function = nullptr;
      void *data = nullptr;
      Hdf5ErrorsOff() {
        H5Eget_auto2(H5E_DEFAULT, &function, &data);
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
      }
      ~Hdf5ErrorsOff() { H5Eset_auto2(H5E_DEFAULT, function, data); }
    };

    /* Frees the memory that HDF5 gave for strings and lists of any length */
    void reclaim(hid_t type, hid_t space, void *buffer) {
#if H5_VERSION_GE(1, 12, 0)
      H5Treclaim(type, space, H5P_DEFAULT, buffer);
#else
      H5Dvlen_reclaim(type, space, H5P_DEFAULT, buffer);
#endif
    }

    /* Tells objects of a HDF5 file apart; empty on failure */
    std::string getObjectKey(hid_t object) {
#if H5_VERSION_GE(1, 12, 0)
      H5O_info2_t info;
      if (H5Oget_info3(object, &info, H5O_INFO_BASIC) < 0) return "";
      return std::string(reinterpret_cast<const char *>(&info.token), sizeof(info.token));
#else
      H5O_info_t info;
      if (H5Oget_info2(object, &info, H5O_INFO_BASIC) < 0) return "";
      return std::to_string(info.addr);
#endif
    }

    /* A dimension as the NetCDF library sees it */
    struct Dimension {
      std::string name;
      size_t group = 0;         // Index in the groups of the file
      uint64_t scaleLength = 0; // The length of its dataset; without dataset, that of the variable it was made for
      uint64_t length = 0;      // Of an unlimited dimension: the length of the longest variable that has it
      bool isUnlimited = false;
    };

    struct Hdf5File {
      File &file;
      std::vector<Dimension> dimensions;
      std::map<long long, size_t> dimensionById;       // By the number that the NetCDF library gave it
      std::map<std::string, size_t> dimensionByObject; // By its dataset, see getObjectKey
      long long nextDimensionId = 0;
      std::set<std::string> groups; // The groups that were read, see getObjectKey
    };

    /* Reads the values of an attribute with strings. Strings of a fixed length keep their padding. */
    bool readAttributeStrings(hid_t attribute, hid_t type, hid_t space, size_t count, std::vector<std::string> &strings) {
      strings.clear();
      if (count == 0) return true;
      const Hdf5Id memoryType(H5Tget_native_type(type, H5T_DIR_DEFAULT), H5Tclose);
      if (memoryType < 0) return false;
      if (H5Tis_variable_str(type) > 0) {
        std::vector<char *> pointers(count, nullptr);
        if (H5Aread(attribute, memoryType, pointers.data()) < 0) return false;
        for (const char *text: pointers) strings.push_back(text == nullptr ? "" : text);
        reclaim(memoryType, space, pointers.data());
        return true;
      }
      const size_t size = H5Tget_size(memoryType);
      std::string buffer(count * size, '\0');
      if (H5Aread(attribute, memoryType, buffer.data()) < 0) return false;
      for (size_t index = 0; index < count; index++) strings.push_back(buffer.substr(index * size, size));
      return true;
    }

    template <typename Number> bool readAttributeNumbers(hid_t attribute, hid_t memoryType, size_t count, std::vector<Number> &numbers) {
      numbers.assign(count, 0);
      return count == 0 || H5Aread(attribute, memoryType, numbers.data()) >= 0;
    }

    /*
     * Reads DIMENSION_LIST: per dimension of the variable a list of references to the datasets of that dimension. Of each
     * list the first is taken; the NetCDF library writes one.
     */
    bool readDimensionList(hid_t attribute, hid_t space, size_t count, Hdf5Dataset &dataset) {
      dataset.hasScales = true;
      dataset.scales.assign(count, "");
      if (count == 0) return true;
#if H5_VERSION_GE(1, 12, 0)
      const hid_t referenceType = H5T_STD_REF;
#else
      const hid_t referenceType = H5T_STD_REF_OBJ;
#endif
      const Hdf5Id memoryType(H5Tvlen_create(referenceType), H5Tclose);
      std::vector<hvl_t> lists(count);
      if (memoryType < 0 || H5Aread(attribute, memoryType, lists.data()) < 0) return false;
      bool isRead = true;
      for (size_t index = 0; index < count; index++) {
        if (lists[index].len == 0 || lists[index].p == nullptr) continue;
#if H5_VERSION_GE(1, 12, 0)
        const Hdf5Id scale(H5Ropen_object(static_cast<H5R_ref_t *>(lists[index].p), H5P_DEFAULT, H5P_DEFAULT), H5Oclose);
#else
        const Hdf5Id scale(H5Rdereference2(attribute, H5P_DEFAULT, H5R_OBJECT, lists[index].p), H5Oclose);
#endif
        if (scale >= 0) dataset.scales[index] = getObjectKey(scale);
        isRead = isRead && !dataset.scales[index].empty();
      }
      reclaim(memoryType, space, lists.data());
      return isRead;
    }

    /* What the attributes of a group or variable are read into */
    struct AttributeCollector {
      std::string what;     // The group or variable, for messages
      Variable *variable;   // nullptr for a group
      std::string *members; // Of .zattrs, as JSON without the braces
      std::string problem;
    };

    /**
     * Reads an attribute as a member of .zattrs. Like kerchunk writes them: a text as a string, one number as a number, more
     * numbers as a list. The attributes are taken like the NetCDF library shows them: a text of a fixed length is a text
     * (NC_CHAR), strings of any length and lists of texts are strings (NC_STRING).
     *
     * @return Empty on success, otherwise the problem
     */
    std::string readAttribute(hid_t attribute, const std::string &name, AttributeCollector &collector) {
      Variable *variable = collector.variable;
      const std::string problem = "unable to read attribute [" + name + "] of " + collector.what;
      const Hdf5Id type(H5Aget_type(attribute), H5Tclose), space(H5Aget_space(attribute), H5Sclose);
      if (type < 0 || space < 0) return problem;
      // No values for an attribute without data
      const hssize_t numValues = H5Sget_simple_extent_npoints(space);
      if (numValues < 0) return problem;
      const size_t count = (size_t)numValues, typeSize = H5Tget_size(type);
      const H5T_class_t typeClass = H5Tget_class(type);
      const bool isScalar = H5Sget_simple_extent_type(space) == H5S_SCALAR;
      const bool isText = typeClass == H5T_STRING, isInteger = typeClass == H5T_INTEGER && (typeSize == 1 || typeSize == 2 || typeSize == 4 || typeSize == 8);

      // The administration of the NetCDF library
      if (variable != nullptr) {
        Hdf5Dataset &dataset = variable->hdf5;
        std::vector<std::string> strings;
        if (name == "DIMENSION_LIST" && typeClass == H5T_VLEN) return readDimensionList(attribute, space, count, dataset) ? "" : problem;
        if ((name == "CLASS" || name == "NAME") && isText) {
          if (!readAttributeStrings(attribute, type, space, count, strings)) return problem;
          const std::string text = strings.empty() ? "" : strings[0].c_str();
          if (name == "CLASS") dataset.isScale = text == "DIMENSION_SCALE";
          if (name == "NAME") dataset.scaleName = text;
        }
        if (name == "_Netcdf4Dimid" && isInteger && count > 0) {
          std::vector<long long> numbers;
          if (!readAttributeNumbers(attribute, H5T_NATIVE_LLONG, count, numbers)) return problem;
          dataset.dimensionId = numbers[0];
        }
        if (name == "_Netcdf4Coordinates" && isInteger) {
          if (!readAttributeNumbers(attribute, H5T_NATIVE_LLONG, count, dataset.coordinates)) return problem;
          dataset.hasCoordinates = true;
        }
      }
      for (const char *hidden: HIDDEN_ATTRIBUTES) {
        if (name == hidden) return "";
      }

      std::string value;
      ordered_json first;
      bool isFillValue = false;
      if (isText) {
        std::vector<std::string> strings;
        if (!readAttributeStrings(attribute, type, space, count, strings)) return problem;
        if (H5Tis_variable_str(type) <= 0 && (isScalar || count == 0)) {
          std::string text = strings.empty() ? "" : strings[0];
          while (!text.empty() && text.back() == '\0') text.pop_back();
          value = toJsonText(text);
        } else {
          std::vector<std::string> values;
          for (const auto &text: strings) values.push_back(toJsonText(text.c_str()));
          value = toJsonValue(values);
        }
      } else if (isInteger && H5Tget_sign(type) != H5T_SGN_NONE) {
        std::vector<long long> numbers;
        if (!readAttributeNumbers(attribute, H5T_NATIVE_LLONG, count, numbers)) return problem;
        value = toJsonNumbers(numbers, first);
        isFillValue = isFillValueOf(variable, name, 'i', typeSize, count);
      } else if (isInteger) {
        std::vector<unsigned long long> numbers;
        if (!readAttributeNumbers(attribute, H5T_NATIVE_ULLONG, count, numbers)) return problem;
        value = toJsonNumbers(numbers, first);
        isFillValue = isFillValueOf(variable, name, 'u', typeSize, count);
      } else if (typeClass == H5T_FLOAT && typeSize == 4) {
        std::vector<float> numbers;
        if (!readAttributeNumbers(attribute, H5T_NATIVE_FLOAT, count, numbers)) return problem;
        value = toJsonNumbers(numbers, first);
        isFillValue = isFillValueOf(variable, name, 'f', typeSize, count);
      } else if (typeClass == H5T_FLOAT && typeSize == 8) {
        std::vector<double> numbers;
        if (!readAttributeNumbers(attribute, H5T_NATIVE_DOUBLE, count, numbers)) return problem;
        value = toJsonNumbers(numbers, first);
        isFillValue = isFillValueOf(variable, name, 'f', typeSize, count);
      } else {
        CDBWarning("Attribute [%s] of %s has a type that is not text or numbers, it is not written to the kerchunk references", name.c_str(), collector.what.c_str());
        return "";
      }
      addAttribute(name, value, first, isFillValue, variable, *collector.members);
      return "";
    }

    herr_t collectAttribute(hid_t object, const char *name, const H5A_info_t *, void *data) {
      auto &collector = *static_cast<AttributeCollector *>(data);
      const Hdf5Id attribute(H5Aopen(object, name, H5P_DEFAULT), H5Aclose);
      collector.problem = attribute < 0 ? "unable to read attribute [" + std::string(name) + "] of " + collector.what : readAttribute(attribute, name, collector);
      return collector.problem.empty() ? 0 : -1;
    }

    /* Reads the attributes of a group or dataset, in the order that they were made in: the order of the NetCDF library */
    std::string readAttributes(hid_t object, const std::string &what, Variable *variable, std::string &members) {
      AttributeCollector collector = {what, variable, &members, ""};
      if (H5Aiterate2(object, H5_INDEX_CRT_ORDER, H5_ITER_INC, nullptr, collectAttribute, &collector) >= 0) return "";
      return collector.problem.empty() ? "unable to read the attributes of " + what : collector.problem;
    }

    /**
     * Reads a dataset: a variable, a dimension, or both. The dimensions of the variable are set later, by setDimensions,
     * because the dataset of a dimension can come after the variables that have it.
     */
    std::string readDataset(hid_t datasetId, const std::string &linkName, const std::string &path, size_t groupIndex, Hdf5File &hdf5File) {
      File &file = hdf5File.file;
      Variable variable;
      variable.group = file.groups[groupIndex].key;
      // A variable with the name of a dimension that it is not the coordinate of
      variable.name = linkName.rfind(NON_COORDINATE_PREFIX, 0) == 0 ? linkName.substr(NON_COORDINATE_PREFIX.size()) : linkName;
      const std::string what = "variable [" + variable.getKey() + "]";
      Hdf5Dataset &dataset = variable.hdf5;
      dataset.path = path;

      const Hdf5Id type(H5Dget_type(datasetId), H5Tclose), space(H5Dget_space(datasetId), H5Sclose);
      if (type < 0 || space < 0) return "unable to read " + what;
      const H5T_class_t typeClass = H5Tget_class(type);
      const size_t typeSize = H5Tget_size(type);
      const bool hasNumberSize = typeSize == 1 || typeSize == 2 || typeSize == 4 || typeSize == 8;
      bool isVariable = true;
      if (typeClass == H5T_INTEGER && hasNumberSize) {
        variable.kind = H5Tget_sign(type) == H5T_SGN_NONE ? 'u' : 'i';
      } else if (typeClass == H5T_FLOAT && (typeSize == 4 || typeSize == 8)) {
        variable.kind = 'f';
      } else if (typeClass == H5T_STRING && H5Tis_variable_str(type) > 0) {
        variable.kind = 'O';
      } else if (typeClass == H5T_STRING && typeSize == 1) {
        variable.kind = 'S';
      } else if (typeClass == H5T_STRING) {
        return what + " has texts of a fixed length, which is not supported";
      } else if (typeClass == H5T_COMPOUND || typeClass == H5T_ENUM || typeClass == H5T_OPAQUE || typeClass == H5T_VLEN) {
        return what + " has a user-defined type (compound, enum, opaque or variable length), which is not supported";
      } else {
        // The NetCDF library does not show these either
        CDBWarning("The dataset of %s has a type that NetCDF does not have, it is not written to the kerchunk references", what.c_str());
        isVariable = false;
      }
      variable.elementSize = variable.kind == 'O' ? 0 : typeSize;
      variable.dataType = getDataType(variable, H5Tget_order(type) == H5T_ORDER_BE);

      const int rank = H5Sget_simple_extent_ndims(space);
      if (rank < 0) return "unable to read the size of " + what;
      dataset.extent.assign(rank, 0);
      dataset.maxExtent.assign(rank, 0);
      if (rank > 0 && H5Sget_simple_extent_dims(space, dataset.extent.data(), dataset.maxExtent.data()) != rank) return "unable to read the size of " + what;

      const std::string problem = readAttributes(datasetId, what, &variable, variable.attributes);
      if (!problem.empty()) return problem;

      if (dataset.isScale) {
        Dimension dimension;
        dimension.name = linkName;
        dimension.group = groupIndex;
        dimension.scaleLength = rank > 0 ? dataset.extent[0] : 0;
        dimension.isUnlimited = rank > 0 && dataset.maxExtent[0] == H5S_UNLIMITED;
        dataset.ownDimension = hdf5File.dimensions.size();
        hdf5File.dimensions.push_back(dimension);
        if (dataset.dimensionId < 0) dataset.dimensionId = hdf5File.nextDimensionId;
        hdf5File.nextDimensionId = std::max(hdf5File.nextDimensionId, dataset.dimensionId + 1);
        hdf5File.dimensionById[dataset.dimensionId] = dataset.ownDimension;
        const std::string object = getObjectKey(datasetId);
        if (object.empty()) return "unable to read " + what;
        hdf5File.dimensionByObject[object] = dataset.ownDimension;
        // A dimension without a coordinate variable
        if (dataset.scaleName.rfind(DIMENSION_WITHOUT_VARIABLE, 0) == 0) isVariable = false;
      }
      if (isVariable) {
        file.groups[groupIndex].variables.push_back(file.variables.size());
        file.variables.push_back(variable);
      }
      return "";
    }

#if H5_VERSION_GE(1, 12, 0)
    using LinkInfo = H5L_info2_t;
#else
    using LinkInfo = H5L_info_t;
#endif

    herr_t collectLinkName(hid_t, const char *name, const LinkInfo *, void *data) {
      static_cast<std::vector<std::string> *>(data)->push_back(name);
      return 0;
    }

    /**
     * Reads the attributes, the variables and the dimensions of a group and of the groups in it. In the order of the NetCDF
     * library: the order that they were made in when the file keeps that, which NetCDF4 files do, and otherwise by name.
     *
     * @param path Of the group in the file, ending in a slash
     */
    std::string readGroup(hid_t groupId, const std::string &path, Hdf5File &hdf5File) {
      File &file = hdf5File.file;
      const size_t groupIndex = file.groups.size();
      Group group;
      group.key = path.substr(1);
      const std::string what = group.key.empty() ? "the file" : "group [" + group.key + "]";
      // A HDF5 file can have a group in itself
      if (!hdf5File.groups.insert(getObjectKey(groupId)).second) return what + " is in the file more than once, which is not supported";
      std::string problem = readAttributes(groupId, what, nullptr, group.attributes);
      if (!problem.empty()) return problem;
      file.groups.push_back(group);

      unsigned int orderFlags = 0;
      {
        const Hdf5Id createProperties(H5Gget_create_plist(groupId), H5Pclose);
        if (createProperties >= 0) H5Pget_link_creation_order(createProperties, &orderFlags);
      }
      const H5_index_t order = (orderFlags & H5P_CRT_ORDER_TRACKED) != 0 ? H5_INDEX_CRT_ORDER : H5_INDEX_NAME;
      std::vector<std::string> names, groupNames;
#if H5_VERSION_GE(1, 12, 0)
      const herr_t status = H5Literate2(groupId, order, H5_ITER_INC, nullptr, collectLinkName, &names);
#else
      const herr_t status = H5Literate(groupId, order, H5_ITER_INC, nullptr, collectLinkName, &names);
#endif
      if (status < 0) return "unable to read what is in " + what;
      for (const auto &name: names) {
        const Hdf5Id object(H5Oopen(groupId, name.c_str(), H5P_DEFAULT), H5Oclose);
        if (object < 0) return "unable to read [" + name + "] of " + what;
        const H5I_type_t objectType = H5Iget_type(object);
        if (objectType == H5I_DATASET) problem = readDataset(object, name, path + name, groupIndex, hdf5File);
        if (objectType == H5I_GROUP) groupNames.push_back(name);
        if (!problem.empty()) return problem;
      }
      // The groups after the datasets, like the NetCDF library does
      for (const auto &name: groupNames) {
        const Hdf5Id child(H5Gopen2(groupId, name.c_str(), H5P_DEFAULT), H5Gclose);
        if (child < 0) return "unable to read group [" + group.key + name + "]";
        file.groups[groupIndex].children.push_back(file.groups.size());
        problem = readGroup(child, path + name + "/", hdf5File);
        if (!problem.empty()) return problem;
      }
      return "";
    }

    /*
     * The dimension of a variable of which the dataset does not say what its dimensions are, like in a HDF5 file that was not
     * written by the NetCDF library. Like the NetCDF library does: a dimension of the group that has the same length and that
     * the variable does not have yet, or else a new one with the name phony_dim_<number>.
     *
     * @param used The dimensions that the variable has already
     */
    size_t getDimensionByLength(size_t groupIndex, uint64_t length, bool isUnlimited, const std::vector<size_t> &used, Hdf5File &hdf5File) {
      for (size_t index = 0; index < hdf5File.dimensions.size(); index++) {
        const Dimension &dimension = hdf5File.dimensions[index];
        const bool isUsed = std::find(used.begin(), used.end(), index) != used.end();
        if (dimension.group == groupIndex && dimension.scaleLength == length && dimension.isUnlimited == isUnlimited && !isUsed) return index;
      }
      Dimension dimension;
      dimension.name = "phony_dim_" + std::to_string(hdf5File.nextDimensionId++);
      dimension.group = groupIndex;
      dimension.scaleLength = length;
      dimension.isUnlimited = isUnlimited;
      hdf5File.dimensions.push_back(dimension);
      return hdf5File.dimensions.size() - 1;
    }

    /**
     * Finds the dimensions of the variables of a group and of the groups in it, like the NetCDF library does. In this order:
     * the numbers of the dimensions in _Netcdf4Coordinates, the dimension that the dataset itself is of (a coordinate
     * variable), the datasets of the dimensions in DIMENSION_LIST, and else by length. The groups in a group go first, which
     * sets the numbers in the names of dimensions that are found by length.
     */
    std::string findDimensions(size_t groupIndex, Hdf5File &hdf5File) {
      File &file = hdf5File.file;
      // By index: the lists are not changed here, but this keeps it right when they are
      for (size_t child = 0; child < file.groups[groupIndex].children.size(); child++) {
        const std::string problem = findDimensions(file.groups[groupIndex].children[child], hdf5File);
        if (!problem.empty()) return problem;
      }
      for (const size_t variableIndex: file.groups[groupIndex].variables) {
        Variable &variable = file.variables[variableIndex];
        Hdf5Dataset &dataset = variable.hdf5;
        const size_t rank = dataset.extent.size();
        dataset.dimensions.assign(rank, NONE);
        if (dataset.hasCoordinates) {
          if (dataset.coordinates.size() != rank) return "variable [" + variable.getKey() + "]: _Netcdf4Coordinates does not have its dimensions";
          for (size_t dim = 0; dim < rank; dim++) {
            const auto found = hdf5File.dimensionById.find(dataset.coordinates[dim]);
            if (found == hdf5File.dimensionById.end()) return "variable [" + variable.getKey() + "]: a dimension in _Netcdf4Coordinates is not in the file";
            dataset.dimensions[dim] = found->second;
          }
        } else if (dataset.ownDimension != NONE && rank == 1) {
          dataset.dimensions[0] = dataset.ownDimension;
        } else if (dataset.hasScales && dataset.scales.size() == rank) {
          for (size_t dim = 0; dim < rank; dim++) {
            const auto found = hdf5File.dimensionByObject.find(dataset.scales[dim]);
            if (found != hdf5File.dimensionByObject.end()) dataset.dimensions[dim] = found->second;
          }
        }
        for (size_t dim = 0; dim < rank; dim++) {
          if (dataset.dimensions[dim] != NONE) continue;
          const std::vector<size_t> used(dataset.dimensions.begin(), dataset.dimensions.begin() + dim);
          dataset.dimensions[dim] = getDimensionByLength(groupIndex, dataset.extent[dim], dataset.maxExtent[dim] == H5S_UNLIMITED, used, hdf5File);
        }
      }
      return "";
    }

    /*
     * Sets the shape and the names of the dimensions of the variables. An unlimited dimension is as long as the longest
     * variable that has it; a variable that is shorter reads as its fill value from there on.
     */
    void setShapes(Hdf5File &hdf5File) {
      for (const auto &variable: hdf5File.file.variables) {
        for (size_t dim = 0; dim < variable.hdf5.extent.size(); dim++) {
          Dimension &dimension = hdf5File.dimensions[variable.hdf5.dimensions[dim]];
          dimension.length = std::max<uint64_t>(dimension.length, variable.hdf5.extent[dim]);
        }
      }
      for (auto &variable: hdf5File.file.variables) {
        std::vector<std::string> names;
        for (size_t dim = 0; dim < variable.hdf5.extent.size(); dim++) {
          const Dimension &dimension = hdf5File.dimensions[variable.hdf5.dimensions[dim]];
          names.push_back(dimension.name);
          variable.shape.push_back(dimension.isUnlimited ? dimension.length : variable.hdf5.extent[dim]);
        }
        variable.dimensions = toJsonList(names);
      }
    }

    /**
     * The filters of a dataset as the filters of numcodecs. HDF5 applies its filters in the order of the list when it writes a
     * chunk, and so does Zarr, so the order is kept. That matters: the NetCDF library puts the checksum (fletcher32) before
     * shuffle and deflate, other writers of HDF5 put it last.
     */
    std::string readFilters(hid_t createProperties, Variable &variable) {
      const int numFilters = H5Pget_nfilters(createProperties);
      if (numFilters < 0) return "unable to read the filters";
      ordered_json filters = ordered_json::array();
      for (int index = 0; index < numFilters; index++) {
        unsigned int flags = 0, config = 0, values[32] = {};
        size_t numValues = 32;
        char name[64] = "";
        const H5Z_filter_t filter = H5Pget_filter2(createProperties, index, &flags, &numValues, values, sizeof(name), name, &config);
        if (filter == H5Z_FILTER_DEFLATE && numValues >= 1) {
          filters.push_back({{"id", "zlib"}, {"level", values[0]}});
        } else if (filter == H5Z_FILTER_SHUFFLE) {
          filters.push_back({{"id", "shuffle"}, {"elementsize", numValues >= 1 ? (size_t)values[0] : variable.elementSize}});
        } else if (filter == H5Z_FILTER_FLETCHER32) {
          filters.push_back({{"id", "fletcher32"}});
        } else if (filter == FILTER_ZSTD) {
          filters.push_back({{"id", "zstd"}, {"level", numValues >= 1 ? (int)values[0] : 3}});
        } else if (filter == FILTER_BLOSC) {
          // A chunk of blosc says itself how it was compressed; these are for readers that show them
          static const char *compressors[] = {"blosclz", "lz4", "lz4hc", "snappy", "zlib", "zstd"};
          const unsigned int compressor = numValues >= 7 ? values[6] : 0;
          filters.push_back({{"id", "blosc"},
                             {"cname", compressor < 6 ? compressors[compressor] : "blosclz"},
                             {"clevel", numValues >= 5 ? values[4] : 5},
                             {"shuffle", numValues >= 6 ? values[5] : 1},
                             {"blocksize", 0}});
        } else {
          return "filter " + std::to_string(filter) + (name[0] != '\0' ? " (" + std::string(name) + ")" : "") + " is not supported";
        }
      }
      if (!filters.empty()) variable.filters = filters;
      return "";
    }

    /* Adds a chunk of a chunked dataset. Returns empty on success, otherwise the problem. */
    std::string addChunk(Variable &variable, const hsize_t *offset, unsigned int filterMask, haddr_t address, hsize_t size) {
      if (address == HADDR_UNDEF || size == 0) return "";
      if (filterMask != 0) return "a chunk was written without one of the filters";
      Chunk chunk;
      for (size_t dim = 0; dim < variable.shape.size(); dim++) {
        // Outside of what the NetCDF library shows of the variable
        if (offset[dim] >= variable.shape[dim]) return "";
        chunk.index.push_back(offset[dim] / variable.chunks[dim]);
      }
      chunk.offset = address;
      chunk.length = size;
      variable.chunkList.push_back(chunk);
      return "";
    }

#if H5_VERSION_GE(1, 14, 0)
    struct ChunkCollector {
      Variable *variable;
      std::string problem;
    };

    int collectChunk(const hsize_t *offset, unsigned int filterMask, haddr_t address, hsize_t size, void *data) {
      auto *collector = (ChunkCollector *)data;
      collector->problem = addChunk(*collector->variable, offset, filterMask, address, size);
      return collector->problem.empty() ? H5_ITER_CONT : H5_ITER_ERROR;
    }
#endif

    std::string readChunks(hid_t dataset, Variable &variable) {
#if H5_VERSION_GE(1, 14, 0)
      // Goes through the index of the chunks once
      ChunkCollector collector = {&variable, ""};
      if (H5Dchunk_iter(dataset, H5P_DEFAULT, collectChunk, &collector) < 0) return collector.problem.empty() ? "unable to read where its chunks are" : collector.problem;
#else
      hsize_t numChunks = 0;
      if (H5Dget_num_chunks(dataset, H5S_ALL, &numChunks) < 0) return "unable to read where its chunks are";
      std::vector<hsize_t> offset(variable.shape.size() + 1);
      for (hsize_t index = 0; index < numChunks; index++) {
        unsigned int filterMask = 0;
        haddr_t address = HADDR_UNDEF;
        hsize_t size = 0;
        if (H5Dget_chunk_info(dataset, H5S_ALL, index, offset.data(), &filterMask, &address, &size) < 0) return "unable to read where its chunks are";
        const std::string problem = addChunk(variable, offset.data(), filterMask, address, size);
        if (!problem.empty()) return problem;
      }
#endif
      return "";
    }

    /*
     * The fill value that HDF5 gives for chunks that were never written. The NetCDF library sets it for every variable: to the
     * _FillValue, or else to its default fill value.
     */
    void readStorageFillValue(hid_t createProperties, Variable &variable) {
      H5D_fill_value_t defined = H5D_FILL_VALUE_UNDEFINED;
      if (H5Pfill_value_defined(createProperties, &defined) < 0 || defined == H5D_FILL_VALUE_UNDEFINED) return;
      if (variable.kind == 'i') {
        long long value = 0;
        if (H5Pget_fill_value(createProperties, H5T_NATIVE_LLONG, &value) >= 0) variable.fillValue = value;
      } else if (variable.kind == 'u') {
        unsigned long long value = 0;
        if (H5Pget_fill_value(createProperties, H5T_NATIVE_ULLONG, &value) >= 0) variable.fillValue = value;
      } else if (variable.kind == 'f' && variable.elementSize == 4) {
        float value = 0;
        if (H5Pget_fill_value(createProperties, H5T_NATIVE_FLOAT, &value) >= 0) variable.fillValue = toFillValue(value);
      } else if (variable.kind == 'f') {
        double value = 0;
        if (H5Pget_fill_value(createProperties, H5T_NATIVE_DOUBLE, &value) >= 0) variable.fillValue = toFillValue(value);
      }
    }

    /**
     * Reads a variable with strings of any length. HDF5 stores these in a heap, which cannot be pointed to, so the strings go in
     * the reference file itself, with the vlen-utf8 filter of numcodecs: like kerchunk does.
     */
    std::string readStrings(hid_t dataset, hid_t type, hid_t space, Variable &variable) {
      variable.filters = ordered_json::array({{{"id", VLEN_UTF8}}});
      setOneChunk(variable);
      const size_t numElements = getNumElements(variable), rank = variable.shape.size();
      if (numElements == 0) return "";
      // Empty where the dataset is shorter than the variable
      std::vector<std::string> strings(numElements);
      size_t numStored = 1;
      for (const hsize_t length: variable.hdf5.extent) numStored *= length;
      if (numStored > 0) {
        const Hdf5Id memoryType(H5Tget_native_type(type, H5T_DIR_DEFAULT), H5Tclose);
        std::vector<char *> pointers(numStored, nullptr);
        if (memoryType < 0 || H5Dread(dataset, memoryType, H5S_ALL, H5S_ALL, H5P_DEFAULT, pointers.data()) < 0) return "unable to read its strings";
        std::vector<size_t> index(rank, 0);
        for (size_t stored = 0; stored < numStored; stored++) {
          size_t position = 0;
          for (size_t dim = 0; dim < rank; dim++) position = position * variable.shape[dim] + index[dim];
          if (pointers[stored] != nullptr) strings[position] = pointers[stored];
          for (size_t dim = rank; dim-- > 0;) {
            if (++index[dim] < variable.hdf5.extent[dim]) break;
            index[dim] = 0;
          }
        }
        reclaim(memoryType, space, pointers.data());
      }
      Chunk chunk;
      chunk.index.assign(rank, 0);
      chunk.isInline = true;
      chunk.data = encodeStrings(strings);
      variable.chunkList.push_back(chunk);
      return "";
    }

    /* Reads how a variable of a NetCDF4 file is stored. Returns empty on success, otherwise the problem. */
    std::string readStorage(hid_t file, Variable &variable) {
      const Hdf5Id dataset(H5Dopen2(file, variable.hdf5.path.c_str(), H5P_DEFAULT), H5Dclose);
      if (dataset < 0) return "unable to open its dataset";
      const Hdf5Id createProperties(H5Dget_create_plist(dataset), H5Pclose), type(H5Dget_type(dataset), H5Tclose), space(H5Dget_space(dataset), H5Sclose);
      if (createProperties < 0 || type < 0 || space < 0) return "unable to read its dataset";
      if (H5Pget_external_count(createProperties) > 0) return "its data is in another file, which is not supported";
      if (variable.kind == 'O') return readStrings(dataset, type, space, variable);
      std::string problem = readFilters(createProperties, variable);
      if (!problem.empty()) return problem;

      switch (H5Pget_layout(createProperties)) {
      case H5D_CHUNKED: {
        std::vector<hsize_t> chunkSizes(variable.shape.size() + 1);
        if (H5Pget_chunk(createProperties, (int)variable.shape.size(), chunkSizes.data()) != (int)variable.shape.size()) return "unable to read the size of its chunks";
        for (size_t dim = 0; dim < variable.shape.size(); dim++) variable.chunks.push_back(std::max<size_t>(chunkSizes[dim], 1));
        problem = readChunks(dataset, variable);
        if (!problem.empty()) return problem;
        break;
      }
      case H5D_CONTIGUOUS: {
        setOneChunk(variable);
        const haddr_t address = H5Dget_offset(dataset);
        const hsize_t size = H5Dget_storage_size(dataset);
        if (address != HADDR_UNDEF && size > 0) {
          Chunk chunk;
          chunk.index.assign(variable.shape.size(), 0);
          chunk.offset = address;
          chunk.length = size;
          variable.chunkList.push_back(chunk);
        }
        break;
      }
      case H5D_COMPACT: {
        // The data is in the header of the dataset, which has no position that HDF5 tells. It is small: it goes in the reference file
        setOneChunk(variable);
        const size_t numBytes = getNumElements(variable) * variable.elementSize;
        if (numBytes > 0) {
          Chunk chunk;
          chunk.index.assign(variable.shape.size(), 0);
          chunk.isInline = true;
          chunk.data.resize(numBytes);
          // Read in the type of the file, so as the bytes that are stored
          if (H5Dread(dataset, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, chunk.data.data()) < 0) return "unable to read its data";
          variable.chunkList.push_back(chunk);
        }
        break;
      }
      default:
        return "it is stored in a way that is not supported (virtual dataset)";
      }

      // A chunk that is not there reads as the fill value. Without a _FillValue, that is the fill value of the storage.
      if (!variable.hasFillValueAttribute && variable.chunkList.size() < getNumChunks(variable)) readStorageFillValue(createProperties, variable);
      return "";
    }

    /**
     * Reads a NetCDF4 file with the HDF5 library alone: the groups, variables, dimensions and attributes as the NetCDF
     * library shows them, and where the data of the variables is. The NetCDF library is not used, because it cannot read an
     * object over HTTP(S) with the requests and credentials of adaguc-server; the HDF5 library can, through a BufferedFile.
     *
     * @return Empty on success, otherwise the problem
     */
    std::string readHdf5File(ObjectStore::BufferedFile &source, File &file) {
      const Hdf5ErrorsOff errorsOff;
      const Hdf5Id hdf5FileId(ObjectStore::openHdf5File(source), H5Fclose);
      if (hdf5FileId < 0) return "unable to open the file with the HDF5 library";
      Hdf5File hdf5File = {file, {}, {}, {}, 0, {}};
      std::string problem;
      {
        const Hdf5Id root(H5Gopen2(hdf5FileId, "/", H5P_DEFAULT), H5Gclose);
        if (root < 0) return "unable to read the file";
        problem = readGroup(root, "/", hdf5File);
      }
      if (problem.empty()) problem = findDimensions(0, hdf5File);
      if (!problem.empty()) return problem;
      setShapes(hdf5File);
      for (auto &variable: file.variables) {
        problem = readStorage(hdf5FileId, variable);
        if (!problem.empty()) return "variable [" + variable.getKey() + "]: " + problem;
      }
      return "";
    }

    /*******************************************************************************************************************
     * NetCDF3: the header is read here
     *******************************************************************************************************************/

    /* Reads the header of a NetCDF3 file from front to back. After a failure everything reads as zero. */
    struct ClassicHeaderReader {
      // A name or the values of an attribute can have this many bytes: more means that this is not a header
      static constexpr uint64_t MAX_ITEM_BYTES = 64 * 1024 * 1024;

      ObjectStore::BufferedFile &source;
      uint64_t position = 0;
      bool failed = false;

      void read(char *destination, uint64_t numBytes) {
        memset(destination, 0, numBytes);
        if (failed || position > source.getSize() || numBytes > source.getSize() - position || source.read(position, numBytes, destination) != 0) {
          failed = true;
          return;
        }
        position += numBytes;
      }

      /* A whole number of 4 or 8 bytes; NetCDF3 is big endian */
      uint64_t readNumber(size_t numBytes) {
        char bytes[8];
        read(bytes, numBytes);
        uint64_t value = 0;
        for (size_t byte = 0; byte < numBytes; byte++) value = (value << 8) | (unsigned char)bytes[byte];
        return value;
      }

      /* Bytes that are followed by padding to a multiple of 4 bytes */
      std::string readPadded(uint64_t numBytes) {
        if (numBytes > MAX_ITEM_BYTES) failed = true;
        if (failed) return "";
        std::string data(numBytes, '\0');
        read(data.data(), numBytes);
        position += (4 - numBytes % 4) % 4;
        return failed ? "" : data;
      }
    };

    /* Sets the kind and size of the numpy data type of a type in the header of a NetCDF3 file; false when there is no such type */
    bool getClassicType(uint64_t type, char &kind, size_t &size) {
      // byte, char, short, int, float, double, and in the 64-bit data format: ubyte, ushort, uint, int64, uint64
      static const char kinds[] = {0, 'i', 'S', 'i', 'i', 'f', 'f', 'u', 'u', 'u', 'i', 'u'};
      static const size_t sizes[] = {0, 1, 1, 2, 4, 4, 8, 1, 2, 4, 8, 8};
      if (type < 1 || type > 11) return false;
      kind = kinds[type];
      size = sizes[type];
      return true;
    }

    struct ClassicAttribute {
      std::string name, data; // The values as they are in the file
      char kind = 0;
      size_t size = 0;
    };

    /* A value of an attribute or dimension list: a big endian number of size bytes */
    uint64_t getClassicBits(const std::string &data, size_t index, size_t size) {
      uint64_t bits = 0;
      for (size_t byte = 0; byte < size; byte++) bits = (bits << 8) | (unsigned char)data[index * size + byte];
      return bits;
    }

    /* Adds the attributes of a NetCDF3 file to the members of .zattrs, like readAttribute does for NetCDF4 */
    void addClassicAttributes(const std::vector<ClassicAttribute> &attributes, Variable *variable, std::string &members) {
      for (const auto &attribute: attributes) {
        const size_t count = attribute.data.size() / attribute.size;
        std::string value;
        ordered_json first;
        if (attribute.kind == 'S') {
          std::string text = attribute.data;
          while (!text.empty() && text.back() == '\0') text.pop_back();
          addAttribute(attribute.name, toJsonText(text), first, false, variable, members);
          continue;
        }
        if (attribute.kind == 'i') {
          std::vector<long long> numbers;
          for (size_t index = 0; index < count; index++) {
            const uint64_t bits = getClassicBits(attribute.data, index, attribute.size);
            // The sign is in the first bit of the number in the file
            const int shift = 64 - 8 * (int)attribute.size;
            numbers.push_back((long long)(bits << shift) >> shift);
          }
          value = toJsonNumbers(numbers, first);
        } else if (attribute.kind == 'u') {
          std::vector<unsigned long long> numbers;
          for (size_t index = 0; index < count; index++) numbers.push_back(getClassicBits(attribute.data, index, attribute.size));
          value = toJsonNumbers(numbers, first);
        } else if (attribute.size == 4) {
          std::vector<float> numbers(count);
          for (size_t index = 0; index < count; index++) {
            const uint32_t bits = (uint32_t)getClassicBits(attribute.data, index, 4);
            memcpy(&numbers[index], &bits, 4);
          }
          value = toJsonNumbers(numbers, first);
        } else {
          std::vector<double> numbers(count);
          for (size_t index = 0; index < count; index++) {
            const uint64_t bits = getClassicBits(attribute.data, index, 8);
            memcpy(&numbers[index], &bits, 8);
          }
          value = toJsonNumbers(numbers, first);
        }
        addAttribute(attribute.name, value, first, isFillValueOf(variable, attribute.name, attribute.kind, attribute.size, count), variable, members);
      }
    }

    /**
     * Reads a NetCDF3 file: the classic format (CDF-1), 64-bit offset (CDF-2) and 64-bit data (CDF-5). All there is to know is
     * in its header, see https://docs.unidata.ucar.edu/netcdf-c/current/file_format_specifications.html
     *
     * @return Empty on success, otherwise the problem
     */
    std::string readClassicFile(ObjectStore::BufferedFile &source, File &file) {
      ClassicHeaderReader reader = {source};
      char magic[4];
      reader.read(magic, 4);
      if (reader.failed || memcmp(magic, "CDF", 3) != 0 || (magic[3] != 1 && magic[3] != 2 && magic[3] != 5)) return "the file is not a NetCDF3 file";
      const int version = magic[3];
      // The lengths and counts in the header are 8 bytes in CDF-5, the offsets of the data in CDF-2 and CDF-5
      const size_t countSize = version == 5 ? 8 : 4, offsetSize = version == 1 ? 4 : 8;
      const uint64_t TAG_DIMENSION = 10, TAG_VARIABLE = 11, TAG_ATTRIBUTE = 12;
      const std::string problem = "unable to read the header of the file";

      // Reads the tag and the length of a list; a list without elements has no tag
      const auto readListLength = [&](uint64_t expectedTag) -> uint64_t {
        const uint64_t tag = reader.readNumber(4), length = reader.readNumber(countSize);
        if (tag != expectedTag && !(tag == 0 && length == 0)) reader.failed = true;
        return reader.failed ? 0 : length;
      };
      const auto readName = [&]() { return reader.readPadded(reader.readNumber(countSize)); };
      const auto readAttributes = [&]() {
        std::vector<ClassicAttribute> attributes;
        const uint64_t numAttributes = readListLength(TAG_ATTRIBUTE);
        for (uint64_t index = 0; index < numAttributes && !reader.failed; index++) {
          ClassicAttribute attribute;
          attribute.name = readName();
          if (!getClassicType(reader.readNumber(4), attribute.kind, attribute.size)) reader.failed = true;
          const uint64_t numValues = reader.readNumber(countSize);
          if (numValues > ClassicHeaderReader::MAX_ITEM_BYTES) reader.failed = true;
          attribute.data = reader.readPadded(numValues * attribute.size);
          if (!reader.failed) attributes.push_back(attribute);
        }
        return attributes;
      };

      // Of the unlimited dimension; all ones when the writer did not know it
      uint64_t numRecords = reader.readNumber(countSize);
      const bool isNumRecordsKnown = numRecords != (countSize == 4 ? UINT32_MAX : UINT64_MAX);
      std::vector<std::string> dimensionNames;
      std::vector<uint64_t> dimensionLengths;
      size_t recordDimension = NONE;
      const uint64_t numDimensions = readListLength(TAG_DIMENSION);
      for (uint64_t index = 0; index < numDimensions && !reader.failed; index++) {
        dimensionNames.push_back(readName());
        dimensionLengths.push_back(reader.readNumber(countSize));
        // The unlimited dimension has length 0 in the header
        if (dimensionLengths.back() == 0) recordDimension = index;
      }
      Group group;
      addClassicAttributes(readAttributes(), nullptr, group.attributes);
      file.groups.push_back(group);

      std::vector<std::vector<uint64_t>> dimensionsOfVariables;
      const uint64_t numVariables = readListLength(TAG_VARIABLE);
      for (uint64_t index = 0; index < numVariables && !reader.failed; index++) {
        Variable variable;
        variable.name = readName();
        const uint64_t numDims = reader.readNumber(countSize);
        if (numDims > 1024) reader.failed = true;
        const std::string dimensionIds = reader.readPadded(numDims * countSize);
        if (reader.failed) break;
        std::vector<uint64_t> dimensions;
        std::vector<std::string> names;
        for (uint64_t dim = 0; dim < numDims; dim++) {
          dimensions.push_back(getClassicBits(dimensionIds, dim, countSize));
          if (dimensions.back() >= dimensionNames.size()) return problem;
          names.push_back(dimensionNames[dimensions.back()]);
        }
        variable.dimensions = toJsonList(names);
        variable.isRecordVariable = numDims > 0 && dimensions[0] == recordDimension;
        // The attributes come before the type, which says whether a _FillValue is one
        const std::vector<ClassicAttribute> attributes = readAttributes();
        if (!getClassicType(reader.readNumber(4), variable.kind, variable.elementSize)) reader.failed = true;
        reader.readNumber(countSize); // The size of the variable, which is not right for large variables
        variable.classicBegin = reader.readNumber(offsetSize);
        if (reader.failed) break;
        addClassicAttributes(attributes, &variable, variable.attributes);
        // NetCDF3 is big endian
        variable.dataType = getDataType(variable, true);
        file.variables.push_back(variable);
        dimensionsOfVariables.push_back(dimensions);
      }
      if (reader.failed) return problem;
      const uint64_t fileSize = source.getSize();

      // The records are behind the other variables: per record, the data of each record variable, each padded to 4 bytes.
      // With one record variable there is no padding.
      const auto getRecordBytes = [&](size_t index) {
        uint64_t recordBytes = file.variables[index].elementSize;
        for (size_t dim = 1; dim < dimensionsOfVariables[index].size(); dim++) recordBytes *= dimensionLengths[dimensionsOfVariables[index][dim]];
        return recordBytes;
      };
      size_t numRecordVariables = 0;
      uint64_t recordSize = 0, unpaddedRecordSize = 0, firstRecord = UINT64_MAX;
      for (size_t index = 0; index < file.variables.size(); index++) {
        if (!file.variables[index].isRecordVariable) continue;
        numRecordVariables++;
        recordSize += (getRecordBytes(index) + 3) / 4 * 4;
        unpaddedRecordSize += getRecordBytes(index);
        firstRecord = std::min(firstRecord, file.variables[index].classicBegin);
      }
      if (numRecordVariables == 1) recordSize = unpaddedRecordSize;
      // Like the NetCDF library does when the header does not say how many records there are: as many as are in the file
      if (!isNumRecordsKnown) numRecords = numRecordVariables > 0 && recordSize > 0 && fileSize > firstRecord ? (fileSize - firstRecord) / recordSize : 0;

      for (size_t index = 0; index < file.variables.size(); index++) {
        Variable &variable = file.variables[index];
        for (const uint64_t dimension: dimensionsOfVariables[index]) variable.shape.push_back(dimension == recordDimension ? numRecords : dimensionLengths[dimension]);
        const uint64_t begin = variable.classicBegin;
        setOneChunk(variable);
        if (!variable.isRecordVariable) {
          Chunk chunk;
          chunk.index.assign(variable.shape.size(), 0);
          chunk.offset = begin;
          chunk.length = (uint64_t)getNumElements(variable) * variable.elementSize;
          if (chunk.offset > fileSize || chunk.length > fileSize - chunk.offset) return "variable [" + variable.name + "]: the file is shorter than its header says";
          if (chunk.length > 0) variable.chunkList.push_back(chunk);
          continue;
        }
        // One chunk per record
        variable.chunks[0] = 1;
        const uint64_t recordBytes = getRecordBytes(index);
        for (size_t record = 0; record < variable.shape[0] && recordBytes > 0; record++) {
          Chunk chunk;
          chunk.index.assign(variable.shape.size(), 0);
          chunk.index[0] = record;
          chunk.offset = begin + record * recordSize;
          chunk.length = recordBytes;
          if (chunk.offset > fileSize || chunk.length > fileSize - chunk.offset) return "variable [" + variable.name + "]: the file is shorter than its header says";
          variable.chunkList.push_back(chunk);
        }
      }
      return "";
    }

    /*******************************************************************************************************************
     * The reference file
     *******************************************************************************************************************/

    /**
     * Reads the chunks of the variables that are small, so that they go in the reference file itself: reading such a variable
     * then takes no request. A variable is taken whole or not at all, by the size of its chunks as they are stored.
     */
    std::string readSmallVariables(const ObjectStore::BufferedFile &source, File &file, size_t inlineThreshold) {
      std::vector<ObjectStore::ByteRange> ranges;
      std::vector<Chunk *> chunks;
      for (auto &variable: file.variables) {
        uint64_t numBytes = 0;
        bool hasInlineChunks = false;
        for (const auto &chunk: variable.chunkList) {
          numBytes += chunk.length;
          hasInlineChunks = hasInlineChunks || chunk.isInline;
        }
        if (hasInlineChunks || numBytes == 0 || numBytes >= inlineThreshold) continue;
        for (auto &chunk: variable.chunkList) {
          ranges.push_back({source.getUrl(), chunk.offset, chunk.length, source.getS3Region()});
          chunks.push_back(&chunk);
        }
      }
      // All at once: over HTTP(S) that is several at the same time, and what is close to each other with one request
      const auto keep = [&chunks](size_t index, std::string &data) {
        chunks[index]->data.swap(data);
        chunks[index]->isInline = true;
      };
      if (!ranges.empty() && ObjectStore::readByteRanges(ranges, keep) != 0) return "unable to read the data of the small variables";
      return "";
    }

    /*
     * The text of the reference file. Zarr metadata is JSON in a string, like kerchunk writes it. Every reference is on its own
     * line, so that the file can be searched and compared.
     */
    std::string toReferences(File &file, const std::string &location) {
      std::string text = "{\"version\":1,\"refs\":{";
      bool isFirst = true;
      const auto add = [&text, &isFirst](const std::string &key, const std::string &value) {
        text += (isFirst ? "\n" : ",\n") + toJsonText(key) + ":" + value;
        isFirst = false;
      };
      for (const auto &group: file.groups) {
        add(group.key + ".zgroup", toJsonText("{\"zarr_format\":2}"));
        add(group.key + ".zattrs", toJsonText("{" + group.attributes + "}"));
      }
      const std::string locationText = toJsonText(location);
      for (auto &variable: file.variables) {
        const std::string key = variable.getKey();
        const ordered_json zarray = {{"shape", variable.shape},
                                     {"chunks", variable.chunks},
                                     {"dtype", variable.dataType},
                                     {"fill_value", variable.fillValue},
                                     {"order", "C"},
                                     {"filters", variable.filters},
                                     {"dimension_separator", "."},
                                     {"compressor", nullptr},
                                     {"zarr_format", 2}};
        add(key + "/.zarray", toJsonText(zarray.dump()));
        add(key + "/.zattrs", toJsonText("{\"_ARRAY_DIMENSIONS\":" + variable.dimensions + (variable.attributes.empty() ? "" : ",") + variable.attributes + "}"));
        std::sort(variable.chunkList.begin(), variable.chunkList.end());
        for (const auto &chunk: variable.chunkList) {
          // The chunk of an array without dimensions is chunk 0
          std::string chunkKey = chunk.index.empty() ? "0" : "";
          for (size_t dim = 0; dim < chunk.index.size(); dim++) chunkKey += (dim == 0 ? "" : ".") + std::to_string(chunk.index[dim]);
          if (chunk.isInline) {
            add(key + "/" + chunkKey, "\"base64:" + encodeBase64(chunk.data) + "\"");
          } else {
            add(key + "/" + chunkKey, "[" + locationText + "," + std::to_string(chunk.offset) + "," + std::to_string(chunk.length) + "]");
          }
        }
      }
      return text + "\n}}\n";
    }
  } // namespace

  std::string createReferences(const std::string &netcdfFile, const WriterOptions &options, std::string &references) {
    ReferencedFile target;
    std::string location = options.location;
    if (netcdfFile.find("://") == std::string::npos) {
      struct stat fileStatus;
      if (stat(netcdfFile.c_str(), &fileStatus) != 0 || !S_ISREG(fileStatus.st_mode)) return "[" + netcdfFile + "] is not a file on disk";
      target.url = netcdfFile;
      if (location.empty()) {
        char *absolutePath = realpath(netcdfFile.c_str(), nullptr);
        location = absolutePath == nullptr ? netcdfFile : absolutePath;
        free(absolutePath);
      }
    } else {
      const std::string problem = resolveFile(netcdfFile, target);
      if (!problem.empty()) return "unable to read [" + netcdfFile + "]: " + problem;
      // Where it was read from, without what says how to read it, like #mode=s3
      if (location.empty()) location = netcdfFile.substr(0, netcdfFile.find('#'));
    }

    // Both formats are read through this: only the blocks with the headers of the file are read
    ObjectStore::BufferedFile source;
    if (source.open(target.url, target.s3Region) != 0) return "unable to read [" + netcdfFile + "]";
    static const char HDF5_SIGNATURE[] = "\211HDF\r\n\032\n";
    char signature[8] = {};
    const uint64_t signatureSize = std::min<uint64_t>(sizeof(signature), source.getSize());
    if (source.read(0, signatureSize, signature) != 0) return "unable to read [" + netcdfFile + "]";
    File file;
    std::string problem;
    if (signatureSize == 8 && memcmp(signature, HDF5_SIGNATURE, 8) == 0) {
      problem = readHdf5File(source, file);
    } else if (signatureSize >= 4 && memcmp(signature, "CDF", 3) == 0) {
      problem = readClassicFile(source, file);
    } else {
      return "unable to open [" + netcdfFile + "] as a NetCDF file: it is not a NetCDF3 or NetCDF4 file";
    }
    if (problem.empty()) problem = readSmallVariables(source, file, options.inlineThreshold);
    if (!problem.empty()) return "unable to make kerchunk references for [" + netcdfFile + "]: " + problem;
    references = toReferences(file, location);
    return "";
  }

  std::string writeReferenceFile(const std::string &netcdfFile, const WriterOptions &options, const std::string &referenceFile) {
    std::string references;
    const std::string problem = createReferences(netcdfFile, options, references);
    if (!problem.empty()) return problem;
    // Who reads the directory, like a scan of adaguc-server, sees the file when it is complete
    const std::string partFile = referenceFile + "." + std::to_string(getpid()) + ".part";
    FILE *file = fopen(partFile.c_str(), "wb");
    bool isWritten = file != nullptr && fwrite(references.data(), 1, references.size(), file) == references.size();
    if (file != nullptr) isWritten = fclose(file) == 0 && isWritten;
    if (isWritten) isWritten = rename(partFile.c_str(), referenceFile.c_str()) == 0;
    if (!isWritten) {
      const std::string reason = strerror(errno);
      remove(partFile.c_str());
      return "unable to write [" + referenceFile + "]: " + reason;
    }
    return "";
  }

} // namespace Kerchunk
