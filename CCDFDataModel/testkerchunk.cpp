/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Tests the reader of kerchunk references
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

/*
 * Without arguments this runs the tests, from the directory CCDFDataModel of the repository.
 *
 * With arguments it compares NetCDF files with reference files for them, which is a way to check your own reference files:
 *
 *   testkerchunk <file.nc> <references.json> [<file.nc> <references.json> ...]
 *
 * It reads every variable with the NetCDF library and through the references, and tells what differs.
 */

#include "CCDFDataModel.h"
#include "CCDFKerchunkIO.h"
#include "CCDFNetCDFIO.h"
#include "CDebugger.h"
#include "CTString.h"
#include "CTime.h"
#include "chunkCacheSize.h"
#include "objectstore/S3Credentials.h"
#include "objectstore/BufferedFile.h"
#include "objectstore/ByteRangeReader.h"
#include "objectstore/Hdf5BufferedFileDriver.h"
#include "kerchunk/KerchunkChunkCache.h"
#include "kerchunk/KerchunkCodecs.h"
#include "kerchunk/KerchunkReferences.h"
#include "kerchunk/KerchunkWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <hdf5.h>
#include <netcdf.h>
#include <numeric>
#include <set>
#include <unistd.h>
#include <zlib.h>

/* True when the variables hold the same values: bitwise for numbers (also NaN), by text for strings */
static bool haveSameData(CDF::Variable *a, CDF::Variable *b) {
  if (a->getSize() != b->getSize() || a->currentType != b->currentType) return false;
  if (a->currentType == CDF_STRING) {
    for (size_t index = 0; index < a->getSize(); index++) {
      if (strcmp(((char **)a->data)[index], ((char **)b->data)[index]) != 0) return false;
    }
    return true;
  }
  return memcmp(a->data, b->data, a->getSize() * CDF::getTypeSize(a->currentType)) == 0;
}

/* Reads a selection from both variables and compares the data */
static bool readAndCompare(CDF::Variable *expected, CDF::Variable *actual, CDFType type, size_t *start, size_t *count, ptrdiff_t *stride, const std::string &what) {
  expected->freeData();
  actual->freeData();
  if (expected->readData(type, start, count, stride) != 0) {
    CDBError("[FAILED] kerchunk: unable to read %s from the NetCDF file", what.c_str());
    return false;
  }
  if (actual->readData(type, start, count, stride) != 0) {
    CDBError("[FAILED] kerchunk: unable to read %s", what.c_str());
    return false;
  }
  if (!haveSameData(expected, actual)) {
    CDBError("[FAILED] kerchunk: %s differs from the NetCDF file: %lu %s values, expected %lu %s values", what.c_str(), actual->getSize(), CDF::getCDFDataTypeName(actual->currentType).c_str(),
             expected->getSize(), CDF::getCDFDataTypeName(expected->currentType).c_str());
    if (actual->currentType != CDF_STRING && actual->getSize() > 0 && expected->getSize() > 0) {
      for (size_t index = 0; index < actual->getSize() && index < expected->getSize(); index++) {
        if (memcmp((char *)actual->data + index * CDF::getTypeSize(actual->currentType), (char *)expected->data + index * CDF::getTypeSize(actual->currentType),
                   CDF::getTypeSize(actual->currentType)) != 0) {
          CDBError("first difference at element %lu: %f, expected %f", index, actual->getDataAt<double>(index), expected->getDataAt<double>(index));
          break;
        }
      }
    }
    return false;
  }
  return true;
}

/*
 * True when an attribute read through references says the same as the one of the NetCDF file. JSON does not keep the type of
 * numbers, so numbers are compared by value. With lenient, the text of the values may be the same instead: the NetCDF3
 * scanner of kerchunk writes numbers as text.
 */
static bool isSameAttribute(CDF::Attribute *expected, CDF::Attribute *actual, bool lenient) {
  const bool expectedIsText = expected->type == CDF_CHAR || expected->type == CDF_STRING, actualIsText = actual->type == CDF_CHAR || actual->type == CDF_STRING;
  // Kerchunk writes a space for an empty text
  if (expectedIsText && actualIsText) return expected->toString() == actual->toString() || (lenient && CT::trim(expected->toString()) == CT::trim(actual->toString()));
  if (expectedIsText != actualIsText) {
    if (!lenient || expectedIsText) return false;
    // Numbers as text: one number as itself, more as a list like [1 15]
    std::string text = CT::trim(actual->toString());
    if (!text.empty() && text[0] == '[') text = text.substr(1, text.size() - 2);
    std::vector<double> numbers;
    for (const auto &part: CT::split(CT::replace(text, ",", " "), " ")) {
      if (!CT::trim(part).empty()) numbers.push_back(atof(part.c_str()));
    }
    if (numbers.size() != expected->length) return false;
    for (size_t index = 0; index < numbers.size(); index++) {
      const double value = expected->getDataAt<double>(index);
      if (!(numbers[index] == value || std::fabs(numbers[index] - value) <= 1e-6 * std::fabs(value) || (std::isnan(numbers[index]) && std::isnan(value)))) return false;
    }
    return true;
  }
  if (expected->length != actual->length) return false;
  for (size_t index = 0; index < expected->length; index++) {
    const double a = expected->getDataAt<double>(index), b = actual->getDataAt<double>(index);
    // A float attribute comes back as the double nearest to its decimal text
    if (!(a == b || (std::isnan(a) && std::isnan(b)) || std::fabs(a - b) <= 1e-6 * std::fabs(a))) return false;
  }
  return true;
}

/* Returns the number of attributes that are missing or different */
static int compareAttributes(std::vector<CDF::Attribute *> &expected, std::vector<CDF::Attribute *> &actual, const std::string &what, bool lenient) {
  // What the writers of references add: the fill value of the storage, and the calendar that xarray assumes
  static const std::set<std::string> mayBeAdded = {"_FillValue", "calendar"};
  // What the writers leave out, and what only the NetCDF library shows
  static const std::set<std::string> mayBeMissing = {"_NCProperties", "missing_value", "_FillValue"};
  int failed = 0;
  auto find = [](std::vector<CDF::Attribute *> &attributes, const std::string &name) {
    const auto found = std::find_if(attributes.begin(), attributes.end(), [&name](CDF::Attribute *attribute) { return attribute->name == name; });
    return found == attributes.end() ? nullptr : *found;
  };
  for (auto attribute: expected) {
    CDF::Attribute *other = find(actual, attribute->name);
    if (other == nullptr) {
      if (mayBeMissing.count(attribute->name) && lenient) continue;
      CDBError("[FAILED] kerchunk: attribute %s of %s is missing", attribute->name.c_str(), what.c_str());
      failed++;
    } else if (!isSameAttribute(attribute, other, lenient)) {
      CDBError("[FAILED] kerchunk: attribute %s of %s is %s [%s], expected %s [%s]", attribute->name.c_str(), what.c_str(), CDF::getCDFDataTypeName(other->type).c_str(), other->toString().c_str(),
               CDF::getCDFDataTypeName(attribute->type).c_str(), attribute->toString().c_str());
      failed++;
    }
  }
  for (auto attribute: actual) {
    if (find(expected, attribute->name) != nullptr || mayBeAdded.count(attribute->name)) continue;
    CDBError("[FAILED] kerchunk: %s has attribute %s = [%s], which the NetCDF file does not have", what.c_str(), attribute->name.c_str(), attribute->toString().c_str());
    failed++;
  }
  return failed;
}

/**
 * Reads a NetCDF file with the NetCDF library and through a reference file, and expects the same dimensions, variables,
 * attributes and data, for the whole variables and for selections.
 *
 * @param lenient For reference files that were not written for this test: only what is in both is compared, and attributes
 * may differ in the ways that the writers of references are known to change them.
 * @param notInReferences Variables of the NetCDF file that the writer of the references is known to leave out
 * @return The number of differences
 */
static int compareWithNetCDF(const std::string &netcdfFile, const std::string &referenceFile, bool lenient, const std::set<std::string> &notInReferences = {}) {
  int failed = 0;
  const std::string name = referenceFile.substr(referenceFile.find_last_of('/') + 1);
  CDFObject netcdf;
  CDFNetCDFReader netcdfReader;
  netcdf.attachCDFReader(&netcdfReader);
  if (netcdf.open(netcdfFile.c_str()) != 0) {
    CDBError("[FAILED] kerchunk: unable to open the NetCDF file %s", netcdfFile.c_str());
    return 1;
  }
  CDFObject kerchunk;
  CDFKerchunkReader kerchunkReader;
  kerchunk.attachCDFReader(&kerchunkReader);
  if (kerchunk.open(referenceFile.c_str()) != 0) {
    CDBError("[FAILED] kerchunk: unable to open %s", referenceFile.c_str());
    return 1;
  }

  failed += compareAttributes(netcdf.attributes, kerchunk.attributes, name, lenient);
  size_t numCompared = 0;
  for (auto dimension: netcdf.dimensions) {
    auto other = kerchunk.getDimensionNE(dimension->name);
    // A dimension that no variable uses is not in the references
    const bool isUsed = std::any_of(netcdf.variables.begin(), netcdf.variables.end(), [dimension](CDF::Variable *variable) {
      return std::find(variable->dimensionlinks.begin(), variable->dimensionlinks.end(), dimension) != variable->dimensionlinks.end();
    });
    if ((other == nullptr && isUsed && !lenient) || (other != nullptr && other->getSize() != dimension->getSize())) {
      CDBError("[FAILED] kerchunk: dimension %s of %s is missing or has another length", dimension->name.c_str(), name.c_str());
      failed++;
    }
  }
  for (auto variable: kerchunk.variables) {
    if (netcdf.getVariableNE(variable->name) == nullptr && !lenient) {
      CDBError("[FAILED] kerchunk: %s has variable %s, which the NetCDF file does not have", name.c_str(), variable->name.c_str());
      failed++;
    }
  }
  for (auto variable: netcdf.variables) {
    const std::string what = name + ":" + variable->name;
    CDF::Variable *other = kerchunk.getVariableNE(variable->name);
    if (other == nullptr) {
      if (lenient || notInReferences.count(variable->name)) {
        CDBDebug("[NOTE] kerchunk: variable %s is not in the references", what.c_str());
      } else {
        CDBError("[FAILED] kerchunk: variable %s is missing", what.c_str());
        failed++;
      }
      continue;
    }
    std::string dimensions, otherDimensions;
    for (auto dimension: variable->dimensionlinks) dimensions += dimension->name + ",";
    for (auto dimension: other->dimensionlinks) otherDimensions += dimension->name + ",";
    const bool sameDimensions = lenient ? variable->dimensionlinks.size() == other->dimensionlinks.size() : dimensions == otherDimensions;
    if (variable->getNativeType() != other->getNativeType() || !sameDimensions || (variable->isDimension != other->isDimension && !lenient)) {
      CDBError("[FAILED] kerchunk: %s is %s(%s), expected %s(%s)", what.c_str(), CDF::getCDFDataTypeName(other->getNativeType()).c_str(), otherDimensions.c_str(),
               CDF::getCDFDataTypeName(variable->getNativeType()).c_str(), dimensions.c_str());
      failed++;
      continue;
    }
    failed += compareAttributes(variable->attributes, other->attributes, what, lenient);
    numCompared++;

    // The whole variable in its own type
    const CDFType type = variable->getNativeType();
    if (!readAndCompare(variable, other, type, nullptr, nullptr, nullptr, what)) {
      failed++;
      continue;
    }

    // Selections: the same pattern on every dimension, and a different pattern per dimension
    const size_t numDims = variable->dimensionlinks.size();
    bool hasEmptyDimension = false;
    for (auto dimension: variable->dimensionlinks) hasEmptyDimension = hasEmptyDimension || dimension->getSize() == 0;
    for (int pattern = 0; pattern < 10 && numDims > 0 && !hasEmptyDimension; pattern++) {
      std::vector<size_t> start(numDims), count(numDims);
      std::vector<ptrdiff_t> stride(numDims);
      std::string selection;
      for (size_t dim = 0; dim < numDims; dim++) {
        const size_t length = variable->dimensionlinks[dim]->getSize();
        switch (pattern < 5 ? pattern : (pattern + dim) % 5) {
        case 0: // Everything
          start[dim] = 0, count[dim] = length, stride[dim] = 1;
          break;
        case 1: // Every second element
          start[dim] = std::min<size_t>(1, length - 1), count[dim] = std::max<size_t>(1, (length - start[dim] + 1) / 2), stride[dim] = 2;
          break;
        case 2: // A range in the middle
          start[dim] = length / 3, count[dim] = std::max<size_t>(1, length / 2), stride[dim] = 1;
          break;
        case 3: // The last element
          start[dim] = length - 1, count[dim] = 1, stride[dim] = 1;
          break;
        default: // Every third element
          start[dim] = 0, count[dim] = (length + 2) / 3, stride[dim] = 3;
          break;
        }
        selection += CT::printf("[%lu:%lu:%td]", start[dim], count[dim], stride[dim]);
      }
      if (!readAndCompare(variable, other, type, start.data(), count.data(), stride.data(), what + selection)) failed++;
    }
    // The whole variable converted to another type
    if (type != CDF_STRING && !readAndCompare(variable, other, CDF_DOUBLE, nullptr, nullptr, nullptr, what + " as double")) failed++;
    variable->freeData();
    other->freeData();
  }
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: %s is the same as the NetCDF file (%lu variables)", name.c_str(), numCompared);
  }
  return failed;
}

/* Runs a check and counts it when it fails */
#define KERCHUNK_EXPECT(condition, ...)                                                                                                                                                                \
  if (!(condition)) {                                                                                                                                                                                  \
    CDBError("[FAILED] kerchunk: " __VA_ARGS__);                                                                                                                                                       \
    failed++;                                                                                                                                                                                          \
  }

static void logNothing(const char *) {}

/* Parses the text of a reference file; errors are not printed when a failure is expected */
static int parse(const std::string &text, const std::string &location, Kerchunk::References &references, bool expectFailure = false) {
  std::string copy = text;
  if (expectFailure) setErrorFunction(logNothing);
  setWarningFunction(logNothing);
  const int status = Kerchunk::parseReferences(copy, location, references);
  if (expectFailure) setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
  return status;
}

static int testLocations() {
  int failed = 0;
  const std::vector<std::pair<std::string, bool>> locations = {
      {"/data/file.nc.kerchunk.json", true},
      {"/data/FILE.KERCHUNK.JSON", true},
      {"https://example.org/data/file.kerchunk.json", true},
      {"https://example.org/data/file.kerchunk.json?version=2", true},
      {"https://example.org/data/file.json#mode=kerchunk", true},
      {"https://example.org/bucket/file.json#mode=kerchunk,s3", true},
      {"https://example.org/bucket/file.json#mode=s3,kerchunk&aws.region=eu-west-1", true},
      {"s3://bucket/file.json#mode=kerchunk", true},
      // Other things that end in .json or have a fragment
      {"/data/file.json", false},
      {"/data/file.geojson", false},
      {"/data/kerchunk.json", false},
      {"/data/file.nc", false},
      {"https://example.org/bucket/store.zarr#mode=zarr,s3", false},
      {"https://example.org/data/file.kerchunk.json#mode=zarr", false},
  };
  for (const auto &location: locations) {
    KERCHUNK_EXPECT(CDFKerchunkReader::isKerchunkLocation(location.first) == location.second, "[%s] should %sbe a kerchunk location", location.first.c_str(), location.second ? "" : "not ");
  }
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: locations");
  }
  return failed;
}

static int testReferenceFiles() {
  int failed = 0;
  Kerchunk::References references;
  const std::string metadata = R"(".zgroup": "{\"zarr_format\":2}", "a/.zarray": "{\"shape\":[2],\"chunks\":[1],\"dtype\":\"<f4\",\"fill_value\":NaN,\"order\":\"C\",\"filters\":null,\"compressor\":null,\"zarr_format\":2}")";

  // Version 1: files relative to the reference file, on disk, with a template, text and base64
  const std::string version1 = R"({"version": 1, "templates": {"u": "/archive/2024"}, "refs": {)" + metadata + R"(,
    "a/.zattrs": {"_ARRAY_DIMENSIONS": ["x"], "units": "K"},
    "a/0": ["file.nc", 100, 4], "a/1": ["{{u}}/other file.nc", 200, 4], "b/0": ["sub/file.nc"], "b/1": ["file:///abs/file.nc", 0, 8],
    "c/0": "base64:AAECAw==", "c/1": "text\u0000\u0001", "c/2": ["file.nc", 300, 0]}})";
  KERCHUNK_EXPECT(parse(version1, "/data/refs/file.kerchunk.json", references) == 0, "a version 1 reference file is not read");
  KERCHUNK_EXPECT(references.metadata.count(".zgroup") == 1 && references.metadata.count("a/.zarray") == 1 && references.metadata.count("a/.zattrs") == 1, "the metadata is not read");
  KERCHUNK_EXPECT(references.metadata["a/.zarray"]["fill_value"] == "NaN", "NaN in metadata is not read");
  KERCHUNK_EXPECT(references.metadata["a/.zattrs"]["units"] == "K", "metadata as JSON object is not read");
  auto fileOf = [&references](const char *key) { return references.chunks.count(key) ? references.files[references.chunks[key].file].url : std::string("(no reference)"); };
  KERCHUNK_EXPECT(fileOf("a/0") == "/data/refs/file.nc", "relative file: [%s]", fileOf("a/0").c_str());
  KERCHUNK_EXPECT(references.chunks["a/0"].offset == 100 && references.chunks["a/0"].length == 4, "offset and length are not read");
  KERCHUNK_EXPECT(fileOf("a/1") == "/archive/2024/other file.nc", "template: [%s]", fileOf("a/1").c_str());
  KERCHUNK_EXPECT(fileOf("b/0") == "/data/refs/sub/file.nc" && references.chunks["b/0"].length == 0, "whole file: [%s]", fileOf("b/0").c_str());
  KERCHUNK_EXPECT(fileOf("b/1") == "/abs/file.nc", "file URL: [%s]", fileOf("b/1").c_str());
  KERCHUNK_EXPECT(references.files.size() == 4, "the same file is kept %lu times", references.files.size());
  KERCHUNK_EXPECT(references.inlineChunks["c/0"] == std::string("\x00\x01\x02\x03", 4), "base64 data is not decoded");
  KERCHUNK_EXPECT(references.inlineChunks["c/1"] == std::string("text\x00\x01", 6), "text data is not read");
  KERCHUNK_EXPECT(references.inlineChunks.count("c/2") == 1 && references.inlineChunks["c/2"].empty(), "a reference to no bytes is not an empty chunk");

  // Version 0: only the references. Over HTTP, relative files are relative to the URL and nothing is signed.
  const std::string version0 = "{" + metadata + R"(, "a/0": ["dir/a b.nc", 0, 4], "a/1": ["https://other.example.org/x.nc", 0, 4], "b/0": ["s3://bucket/key 1.nc", 0, 4]})";
  KERCHUNK_EXPECT(parse(version0, "https://example.org/data/refs.json?x=1#mode=kerchunk", references) == 0, "a version 0 reference file is not read");
  KERCHUNK_EXPECT(fileOf("a/0") == "https://example.org/data/dir/a%20b.nc", "relative URL: [%s]", fileOf("a/0").c_str());
  KERCHUNK_EXPECT(references.files[references.chunks["a/0"].file].s3Region.empty() && references.files[references.chunks["a/1"].file].s3Region.empty(), "plain HTTP is signed for S3");

  // On S3: s3:// URLs are on the endpoint of the reference file, and only requests to that endpoint are signed
  KERCHUNK_EXPECT(parse(version0, "https://s3.example.org:9000/bucket/data/refs.json#mode=kerchunk,s3&aws.region=eu-test-1", references) == 0, "a reference file on S3 is not read");
  KERCHUNK_EXPECT(fileOf("a/0") == "https://s3.example.org:9000/bucket/data/dir/a%20b.nc", "relative URL on S3: [%s]", fileOf("a/0").c_str());
  KERCHUNK_EXPECT(fileOf("b/0") == "https://s3.example.org:9000/bucket/key%201.nc", "s3 URL: [%s]", fileOf("b/0").c_str());
  KERCHUNK_EXPECT(references.files[references.chunks["a/0"].file].s3Region == "eu-test-1" && references.files[references.chunks["b/0"].file].s3Region == "eu-test-1", "S3 is not signed");
  KERCHUNK_EXPECT(references.files[references.chunks["a/1"].file].s3Region.empty(), "a request to another host is signed");

  // The endpoint of s3:// URLs from the environment
  setenv("AWS_ENDPOINT_URL", "https://objects.example.org/", 1);
  setenv("AWS_REGION", "eu-env-1", 1);
  KERCHUNK_EXPECT(parse(version0, "/data/refs.kerchunk.json", references) == 0, "a reference file with s3 URLs is not read");
  KERCHUNK_EXPECT(fileOf("b/0") == "https://objects.example.org/bucket/key%201.nc", "s3 URL with endpoint from the environment: [%s]", fileOf("b/0").c_str());
  KERCHUNK_EXPECT(references.files[references.chunks["b/0"].file].s3Region == "eu-env-1", "the region is not read from the environment");
  KERCHUNK_EXPECT(parse(version0, "s3://bucket/data/refs.json#mode=kerchunk", references) == 0, "a reference file at a s3 URL is not read");
  KERCHUNK_EXPECT(fileOf("a/0") == "https://objects.example.org/bucket/data/dir/a%20b.nc", "relative to a s3 URL: [%s]", fileOf("a/0").c_str());
  unsetenv("AWS_ENDPOINT_URL");
  unsetenv("AWS_REGION");
  KERCHUNK_EXPECT(parse(version0, "/data/refs.kerchunk.json", references) == 0 && fileOf("b/0") == "https://s3.us-east-1.amazonaws.com/bucket/key%201.nc", "default S3 endpoint: [%s]",
                  fileOf("b/0").c_str());

  // What is refused
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"not JSON", "/data/a.json"},
      {"[1, 2]", "/data/a.json"},
      {R"({"version": 1, "notrefs": {}})", "/data/a.json"},
      {R"({"type": "FeatureCollection", "features": []})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": ["file.nc", 1]})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": ["file.nc", -1, 4]})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": [null, 0, 4]})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": 5})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": "base64:###"})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": ["gs://bucket/file.nc", 0, 4]})", "/data/a.json"},
      {"{" + metadata + R"(, "a/0": ["{{unknown}}/file.nc", 0, 4]})", "/data/a.json"},
      {R"json({"version": 1, "gen": [{"key": "a/{{i}}", "url": "x", "i": "range(3)"}], "refs": {)json" + metadata + "}}", "/data/a.json"},
      {R"({".zgroup": "{not json"})", "/data/a.json"},
      // What is published on the network does not get to read the disk of the server
      {"{" + metadata + R"(, "a/0": ["/etc/passwd", 0, 4]})", "https://example.org/a.json#mode=kerchunk"},
      {"{" + metadata + R"(, "a/0": ["file:///etc/passwd", 0, 4]})", "https://example.org/a.json#mode=kerchunk"},
      {"{" + metadata + "}", "ftp://example.org/a.json#mode=kerchunk"},
      {"{" + metadata + "}", "s3://bucket#mode=kerchunk"},
  };
  for (const auto &item: refused) {
    KERCHUNK_EXPECT(parse(item.first, item.second, references, true) != 0, "this reference file at %s should be refused: %s", item.second.c_str(), item.first.c_str());
  }
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: reference files");
  }
  return failed;
}

static std::string deflateData(const std::string &data, int windowBits) {
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  deflateInit2(&stream, 6, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY);
  std::string output(deflateBound(&stream, data.size()) + 32, 0);
  stream.next_in = (Bytef *)data.data();
  stream.avail_in = (uInt)data.size();
  stream.next_out = (Bytef *)output.data();
  stream.avail_out = (uInt)output.size();
  deflate(&stream, Z_FINISH);
  output.resize(stream.total_out);
  deflateEnd(&stream);
  return output;
}

static int testCodecs() {
  int failed = 0;
  using nlohmann::ordered_json;
  std::string chunk;
  for (int value = 0; value < 3000; value++) {
    const int number = value * 7919;
    chunk.append((const char *)&number, sizeof(number));
  }
  // Shuffled as HDF5 does it: first the first bytes of all elements, then the second bytes, and so on
  std::string shuffled(chunk.size(), 0);
  const size_t numElements = chunk.size() / 4;
  for (size_t element = 0; element < numElements; element++) {
    for (size_t byte = 0; byte < 4; byte++) shuffled[byte * numElements + element] = chunk[element * 4 + byte];
  }
  std::vector<Kerchunk::DecodeStep> steps;

  // A NetCDF4 variable with shuffle, deflate and checksums, with the filters in the order in which they were applied. The NetCDF
  // library puts the checksum first, so that it is shuffled and deflated with the data; HDF5 tools can also put it last.
  std::string withChecksum = chunk + "SUM!", shuffledWithChecksum(withChecksum.size(), 0);
  for (size_t element = 0; element < numElements + 1; element++) {
    for (size_t byte = 0; byte < 4; byte++) shuffledWithChecksum[byte * (numElements + 1) + element] = withChecksum[element * 4 + byte];
  }
  std::string stored = deflateData(shuffledWithChecksum, 15);
  const ordered_json netcdf4Filters = ordered_json::parse(R"([{"id": "fletcher32"}, {"id": "shuffle", "elementsize": 4}, {"id": "zlib", "level": 4}])");
  KERCHUNK_EXPECT(Kerchunk::getDecodeSteps(nullptr, netcdf4Filters, steps).empty() && steps.size() == 3, "the filters of NetCDF4 are not supported");
  KERCHUNK_EXPECT(Kerchunk::decodeChunk(steps, stored, chunk.size()).empty() && stored == chunk, "fletcher32 + shuffle + zlib is not decoded");
  stored = deflateData(shuffled, 15) + "SUM!";
  const ordered_json checksumLast = ordered_json::parse(R"([{"id": "shuffle", "elementsize": 4}, {"id": "zlib", "level": 4}, {"id": "fletcher32"}])");
  KERCHUNK_EXPECT(Kerchunk::getDecodeSteps(nullptr, checksumLast, steps).empty() && steps.size() == 3, "the filters of HDF5 are not supported");
  KERCHUNK_EXPECT(Kerchunk::decodeChunk(steps, stored, chunk.size()).empty() && stored == chunk, "shuffle + zlib + fletcher32 is not decoded");

  // Zlib as compressor, as kerchunk used to write it, and gzip
  stored = deflateData(shuffled, 15);
  KERCHUNK_EXPECT(Kerchunk::getDecodeSteps(ordered_json::parse(R"({"id": "zlib", "level": 1})"), ordered_json::parse(R"([{"id": "shuffle", "elementsize": 4}])"), steps).empty(),
                  "zlib as compressor is not supported");
  KERCHUNK_EXPECT(Kerchunk::decodeChunk(steps, stored, chunk.size()).empty() && stored == chunk, "zlib as compressor is not decoded");
  stored = deflateData(chunk, 15 + 16);
  KERCHUNK_EXPECT(Kerchunk::getDecodeSteps(ordered_json::parse(R"({"id": "gzip"})"), nullptr, steps).empty(), "gzip is not supported");
  KERCHUNK_EXPECT(Kerchunk::decodeChunk(steps, stored, chunk.size()).empty() && stored == chunk, "gzip is not decoded");
  // The size is not always known
  stored = deflateData(chunk, 15);
  Kerchunk::getDecodeSteps(ordered_json::parse(R"({"id": "zlib"})"), nullptr, steps);
  KERCHUNK_EXPECT(Kerchunk::decodeChunk(steps, stored, 0).empty() && stored == chunk, "zlib without known size is not decoded");

  // A chunk that decompresses to more than the chunk can hold is refused, and so is damaged data
  stored = deflateData(chunk + "more", 15);
  KERCHUNK_EXPECT(!Kerchunk::decodeChunk(steps, stored, chunk.size()).empty(), "a chunk that is too large is decoded");
  stored = deflateData(chunk, 15).substr(0, 100);
  KERCHUNK_EXPECT(!Kerchunk::decodeChunk(steps, stored, chunk.size()).empty(), "a truncated chunk is decoded");
  stored = "this is not zlib data";
  KERCHUNK_EXPECT(!Kerchunk::decodeChunk(steps, stored, chunk.size()).empty(), "damaged data is decoded");
  stored = "abc";
  Kerchunk::getDecodeSteps(nullptr, ordered_json::parse(R"([{"id": "fletcher32"}])"), steps);
  KERCHUNK_EXPECT(!Kerchunk::decodeChunk(steps, stored, 0).empty(), "a chunk without room for its checksum is decoded");

  // What is not supported is told, not skipped
  KERCHUNK_EXPECT(!Kerchunk::getDecodeSteps(ordered_json::parse(R"({"id": "lzma"})"), nullptr, steps).empty(), "an unknown compressor is accepted");
  KERCHUNK_EXPECT(!Kerchunk::getDecodeSteps(nullptr, ordered_json::parse(R"([{"id": "fixedscaleoffset"}])"), steps).empty(), "an unknown filter is accepted");
  KERCHUNK_EXPECT(!Kerchunk::getDecodeSteps(nullptr, ordered_json::parse(R"({"id": "zlib"})"), steps).empty(), "filters that are not a list are accepted");

  // Strings of any length
  std::vector<std::string> strings;
  const std::string vlen = std::string("\x02\x00\x00\x00\x03\x00\x00\x00", 8) + "abc" + std::string("\x00\x00\x00\x00", 4);
  KERCHUNK_EXPECT(Kerchunk::decodeVlenUtf8(vlen, strings).empty() && strings.size() == 2 && strings[0] == "abc" && strings[1].empty(), "vlen-utf8 is not decoded");
  KERCHUNK_EXPECT(!Kerchunk::decodeVlenUtf8(vlen.substr(0, 9), strings).empty(), "truncated vlen-utf8 is decoded");
  KERCHUNK_EXPECT(!Kerchunk::decodeVlenUtf8(std::string("\xff\xff\xff\xff", 4), strings).empty(), "vlen-utf8 with a wrong count is decoded");
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: codecs");
  }
  return failed;
}

static int testByteRanges(const std::string &directory) {
  int failed = 0;
  const std::string path = directory + "testkerchunk_ranges.bin";
  std::string content;
  for (int index = 0; index < 5000; index++) content += (char)(index * 31 % 251);
  FILE *file = fopen(path.c_str(), "wb");
  if (file == nullptr || fwrite(content.data(), 1, content.size(), file) != content.size()) {
    CDBError("[FAILED] kerchunk: unable to write %s", path.c_str());
    if (file != nullptr) fclose(file);
    return 1;
  }
  fclose(file);

  // Ranges in any order, overlapping, to the end, and the whole file
  const std::vector<ObjectStore::ByteRange> ranges = {{path, 4000, 1000, ""}, {path, 0, 10, ""}, {path, 5, 10, ""}, {path, 4990, 0, ""}, {path, 0, 0, ""}, {path, 5000, 0, ""}};
  std::vector<std::string> results(ranges.size(), "(not read)");
  KERCHUNK_EXPECT(ObjectStore::readByteRanges(ranges, [&results](size_t index, std::string &data) { results[index] = data; }) == 0, "ranges of a file are not read");
  for (size_t index = 0; index < ranges.size(); index++) {
    const std::string expected = content.substr(ranges[index].offset, ranges[index].length == 0 ? std::string::npos : ranges[index].length);
    KERCHUNK_EXPECT(results[index] == expected, "range %lu of a file has %lu bytes, expected %lu", index, results[index].size(), expected.size());
  }
  setErrorFunction(logNothing);
  setWarningFunction(logNothing);
  auto ignore = [](size_t, std::string &) {};
  KERCHUNK_EXPECT(ObjectStore::readByteRanges({{path, 4990, 11, ""}}, ignore) != 0, "a range beyond the end of a file is read");
  KERCHUNK_EXPECT(ObjectStore::readByteRanges({{path, 5001, 0, ""}}, ignore) != 0, "a range that starts beyond the end of a file is read");
  KERCHUNK_EXPECT(ObjectStore::readByteRanges({{path + ".missing", 0, 1, ""}}, ignore) != 0, "a file that does not exist is read");
  KERCHUNK_EXPECT(ObjectStore::readByteRanges({{directory, 0, 1, ""}}, ignore) != 0, "a directory is read");
  // A file that is read whole is kept in memory, so it has a maximum size; a range of a large file is read. The file is
  // sparse: it takes no space on disk.
  const std::string largePath = directory + "testkerchunk_large.bin";
  FILE *largeFile = fopen(largePath.c_str(), "wb");
  const off_t largeSize = (off_t)513 * 1024 * 1024;
  if (largeFile != nullptr && ftruncate(fileno(largeFile), largeSize) == 0) {
    fclose(largeFile);
    const std::vector<ObjectStore::ByteRange> whole = {{largePath, 0, 0, ""}}, end = {{largePath, (uint64_t)largeSize - 10, 10, ""}};
    KERCHUNK_EXPECT(ObjectStore::readByteRanges(whole, ignore) != 0, "a file of 513 MB is read whole");
    std::string part;
    const int status = ObjectStore::readByteRanges(end, [&part](size_t, std::string &data) { part = data; });
    KERCHUNK_EXPECT(status == 0 && part == std::string(10, 0), "a range of a file of 513 MB is not read");
  } else {
    if (largeFile != nullptr) fclose(largeFile);
    CDBDebug("[NOTE] objectstore: unable to make a large file, the maximum size of a file that is read whole is not tested");
  }
  unlink(largePath.c_str());
  setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
  unlink(path.c_str());
  if (failed == 0) {
    CDBDebug("[OK] objectstore: byte ranges");
  }
  return failed;
}

static int testS3Credentials() {
  int failed = 0;
  ObjectStore::S3Credentials credentials;
  time_t expiration = 0;
  std::string error;

  // The response of the ECS credentials endpoint
  const std::string response = R"({"RoleArn": "arn:aws:iam::123456789012:role/task", "AccessKeyId": "ASIAEXAMPLE", "SecretAccessKey": "secret",
                                   "Token": "token", "Expiration": "2026-12-16T15:30:45Z"})";
  KERCHUNK_EXPECT(ObjectStore::parseContainerCredentials(response, credentials, expiration, error), "container credentials are not read: %s", error.c_str());
  KERCHUNK_EXPECT(credentials.accessKeyId == "ASIAEXAMPLE" && credentials.secretAccessKey == "secret" && credentials.sessionToken == "token", "container credentials are read wrong");
  // 2026-12-16T15:30:45Z
  KERCHUNK_EXPECT(expiration == 1797435045, "the expiration of container credentials is %ld, expected 1797435045", (long)expiration);
  // With fractions of seconds, as EKS Pod Identity gives it
  KERCHUNK_EXPECT(ObjectStore::parseContainerCredentials(R"({"AccessKeyId": "a", "SecretAccessKey": "b", "Token": "c", "Expiration": "2026-12-16T15:30:45.123Z"})", credentials, expiration, error) &&
                      expiration == 1797435045,
                  "an expiration with fractions of seconds is not read");
  const std::vector<std::string> invalidResponses = {
      "",
      "not json",
      "[]",
      R"({"AccessKeyId": "a", "SecretAccessKey": "b", "Expiration": "2026-12-16T15:30:45Z"})",
      R"({"AccessKeyId": "", "SecretAccessKey": "b", "Token": "c", "Expiration": "2026-12-16T15:30:45Z"})",
      R"({"AccessKeyId": "a", "SecretAccessKey": "b", "Token": "c", "Expiration": 1797435045})",
      R"({"AccessKeyId": "a", "SecretAccessKey": "b", "Token": "c", "Expiration": "tomorrow"})",
  };
  for (const auto &invalid: invalidResponses) {
    KERCHUNK_EXPECT(!ObjectStore::parseContainerCredentials(invalid, credentials, expiration, error), "the response [%s] is read as container credentials", invalid.c_str());
  }

  const std::vector<std::pair<std::string, bool>> urls = {
      {"https://credentials.example.org/role", true},
      {"http://127.0.0.1:8080/credentials", true},
      {"http://localhost/credentials", true},
      {"http://[::1]:80/credentials", true},
      {"http://169.254.170.2/v2/credentials/abc", true},
      {"http://169.254.170.23/v1/credentials", true},
      {"http://[fd00:ec2::23]/v1/credentials", true},
      {"http://credentials.example.org/role", false},
      {"http://169.254.170.2.example.org/v2/credentials", false},
      {"http://user@127.0.0.1/credentials", false},
      {"ftp://127.0.0.1/credentials", false},
      {"file:///etc/passwd", false},
  };
  for (const auto &url: urls) {
    KERCHUNK_EXPECT(ObjectStore::isAllowedContainerCredentialsUrl(url.first) == url.second, "[%s] should %sbe allowed for container credentials", url.first.c_str(), url.second ? "" : "not ");
  }

  // Credentials in the environment come first, and the endpoint is then not asked
  const char *names[] = {"AWS_ACCESS_KEY_ID", "AWS_SECRET_ACCESS_KEY", "AWS_SESSION_TOKEN", "AWS_CONTAINER_CREDENTIALS_RELATIVE_URI", "AWS_CONTAINER_CREDENTIALS_FULL_URI"};
  std::vector<std::pair<std::string, const char *>> saved;
  for (const char *name: names) {
    if (getenv(name) != nullptr) saved.push_back({name, strdup(getenv(name))});
    unsetenv(name);
  }
  KERCHUNK_EXPECT(!ObjectStore::getS3Credentials().isSet(), "there are credentials without any in the environment");
  setenv("AWS_ACCESS_KEY_ID", "key", 1);
  setenv("AWS_SECRET_ACCESS_KEY", "secret", 1);
  setenv("AWS_CONTAINER_CREDENTIALS_FULL_URI", "http://127.0.0.1:1/credentials", 1);
  credentials = ObjectStore::getS3Credentials();
  KERCHUNK_EXPECT(credentials.accessKeyId == "key" && credentials.secretAccessKey == "secret" && credentials.sessionToken.empty(), "the credentials in the environment are not used");
  KERCHUNK_EXPECT(credentials.method == "env", "the credentials in the environment come from [%s], expected [env]", credentials.method.c_str());
  // An endpoint over http on another host is not asked
  unsetenv("AWS_ACCESS_KEY_ID");
  unsetenv("AWS_SECRET_ACCESS_KEY");
  setenv("AWS_CONTAINER_CREDENTIALS_FULL_URI", "http://credentials.example.org/role", 1);
  setErrorFunction(logNothing);
  setWarningFunction(logNothing);
  KERCHUNK_EXPECT(!ObjectStore::getS3Credentials().isSet(), "credentials are fetched over http from another host");
  setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
  for (const char *name: names) unsetenv(name);
  for (const auto &value: saved) {
    setenv(value.first.c_str(), value.second, 1);
    free((void *)value.second);
  }

  if (failed == 0) {
    CDBDebug("[OK] objectstore: S3 credentials");
  }
  return failed;
}

static bool writeFile(const std::string &path, const std::string &content) {
  FILE *file = fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = fwrite(content.data(), 1, content.size(), file) == content.size();
  fclose(file);
  return ok;
}

static int testChunkCache() {
  int failed = 0;
  Kerchunk::ChunkCache cache(10);
  cache.put("a", "1234");
  cache.put("b", "5678");
  KERCHUNK_EXPECT(cache.get("a") != nullptr && *cache.get("a") == "1234" && cache.getSize() == 8, "a chunk is not kept");
  // "b" was used longest ago, so it goes first
  cache.put("c", "90");
  cache.put("d", "ab");
  KERCHUNK_EXPECT(cache.get("b") == nullptr && cache.get("a") != nullptr && cache.get("d") != nullptr, "not the chunk that was used longest ago is removed");
  KERCHUNK_EXPECT(cache.getSize() <= 10, "the cache has %lu bytes, more than 10", cache.getSize());
  // A chunk that is kept again replaces the one with the same key
  cache.put("a", "xy");
  KERCHUNK_EXPECT(*cache.get("a") == "xy" && cache.getNumberOfChunks() == 3 && cache.getSize() == 6, "a chunk that is kept again is not replaced");
  // A chunk larger than the cache is not kept, and does not remove the others
  cache.put("e", "this is longer than ten bytes");
  KERCHUNK_EXPECT(cache.get("e") == nullptr && cache.getNumberOfChunks() == 3, "a chunk larger than the cache is kept");
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: chunk cache");
  }
  return failed;
}

/* The size of the chunk cache follows ADAGUC_CHUNK_CACHE_MB, the setting it shares with the NetCDF reader */
static int testChunkCacheSize() {
  int failed = 0;
  const size_t megabyte = 1024 * 1024;
  const char *name = "ADAGUC_CHUNK_CACHE_MB";
  const char *set = getenv(name);
  const std::string before = set == nullptr ? "" : set;

  unsetenv(name);
  KERCHUNK_EXPECT(getChunkCacheSizeFromEnvironment() == 0, "a size is given without %s", name);
  KERCHUNK_EXPECT(Kerchunk::getChunkCacheSize() == 64 * megabyte, "the cache has %lu bytes without %s, expected 64 MB", Kerchunk::getChunkCacheSize(), name);

  setenv(name, "128", 1);
  KERCHUNK_EXPECT(getChunkCacheSizeFromEnvironment() == 128 * megabyte, "%s=128 gives %lu bytes", name, getChunkCacheSizeFromEnvironment());
  KERCHUNK_EXPECT(Kerchunk::getChunkCacheSize() == 128 * megabyte, "the cache has %lu bytes with %s=128", Kerchunk::getChunkCacheSize(), name);

  // What is not a whole number above 0 is ignored, with a warning: the default is kept
  setWarningFunction(logNothing);
  for (const char *value: {"", "0", "-1", "+5", " 5", "5 ", "1.5", "64MB", "many", "99999999999999999999999999"}) {
    setenv(name, value, 1);
    KERCHUNK_EXPECT(getChunkCacheSizeFromEnvironment() == 0, "%s=[%s] gives %lu bytes, expected it to be ignored", name, value, getChunkCacheSizeFromEnvironment());
    KERCHUNK_EXPECT(Kerchunk::getChunkCacheSize() == 64 * megabyte, "the cache has %lu bytes with %s=[%s], expected 64 MB", Kerchunk::getChunkCacheSize(), name, value);
  }
  setWarningFunction(_printWarningStream);

  if (set == nullptr) {
    unsetenv(name);
  } else {
    setenv(name, before.c_str(), 1);
  }
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: size of the chunk cache");
  }
  return failed;
}

/* Reads variable v of a reference file as floats; empty when it cannot be read */
static std::vector<float> readFloats(const std::string &referencePath) {
  CDFObject cdfObject;
  CDFKerchunkReader reader;
  cdfObject.attachCDFReader(&reader);
  CDF::Variable *variable = cdfObject.open(referencePath.c_str()) == 0 ? cdfObject.getVariableNE("v") : nullptr;
  if (variable == nullptr || variable->readData(CDF_FLOAT) != 0) return {};
  return std::vector<float>((float *)variable->data, (float *)variable->data + variable->getSize());
}

/* Reference files that describe something else than their file has */
static int testDamagedReferences(const std::string &directory) {
  int failed = 0;
  const std::string dataPath = directory + "testkerchunk_data.bin", referencePath = directory + "testkerchunk_damaged.kerchunk.json";
  std::string data;
  for (int value = 0; value < 6; value++) {
    const float number = (float)value;
    data.append((const char *)&number, sizeof(number));
  }
  if (!writeFile(dataPath, data)) {
    CDBError("[FAILED] kerchunk: unable to write %s", dataPath.c_str());
    return 1;
  }
  const std::string byteOrder = std::endian::native == std::endian::little ? "<" : ">";
  auto makeReferences = [&](const std::string &chunks, const std::string &dtype, const std::string &filters) {
    return R"({".zgroup": "{\"zarr_format\":2}", "v/.zattrs": "{\"_ARRAY_DIMENSIONS\":[\"y\",\"x\"]}", "v/.zarray": "{\"shape\":[2,3],\"chunks\":[1,3],\"dtype\":\")" + dtype +
           R"(\",\"fill_value\":-1.0,\"order\":\"C\",\"filters\":)" + filters + R"(,\"compressor\":null,\"zarr_format\":2}", )" + chunks + "}";
  };
  struct Case {
    const char *what;
    std::string references;
    bool readable;
    std::vector<float> expected;
  };
  const std::string dtype = byteOrder + "f4";
  const std::vector<Case> cases = {
      {"two chunks", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 0, 12], "v/1.0": ["testkerchunk_data.bin", 12, 12])", dtype, "null"), true, {0, 1, 2, 3, 4, 5}},
      {"a chunk that is not there", makeReferences(R"("v/1.0": ["testkerchunk_data.bin", 12, 12])", dtype, "null"), true, {-1, -1, -1, 3, 4, 5}},
      {"a chunk in the reference file", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 12, 12], "v/1.0": "base64:AAAAAAAAAAAAAAAA")", dtype, "null"), true, {3, 4, 5, 0, 0, 0}},
      {"a chunk that is too short", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 0, 8])", dtype, "null"), false, {}},
      {"a chunk that is too long", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 0, 16])", dtype, "null"), false, {}},
      {"a chunk beyond the end of the file", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 20, 12])", dtype, "null"), false, {}},
      {"a file that is not there", makeReferences(R"("v/0.0": ["testkerchunk_missing.bin", 0, 12])", dtype, "null"), false, {}},
      {"data that is not compressed as the references say", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 0, 12])", dtype, R"([{\"id\":\"zlib\",\"level\":1}])"), false, {}},
      {"a filter that is not supported", makeReferences(R"("v/0.0": ["testkerchunk_data.bin", 0, 12])", dtype, R"([{\"id\":\"lzma\"}])"), false, {}},
  };
  for (const auto &item: cases) {
    if (!writeFile(referencePath, item.references)) {
      CDBError("[FAILED] kerchunk: unable to write %s", referencePath.c_str());
      return failed + 1;
    }
    CDFObject cdfObject;
    CDFKerchunkReader reader;
    cdfObject.attachCDFReader(&reader);
    KERCHUNK_EXPECT(cdfObject.open(referencePath.c_str()) == 0, "references with %s are not opened", item.what);
    CDF::Variable *variable = cdfObject.getVariableNE("v");
    if (variable == nullptr) {
      CDBError("[FAILED] kerchunk: references with %s have no variable", item.what);
      failed++;
      continue;
    }
    if (!item.readable) setErrorFunction(logNothing);
  setWarningFunction(logNothing);
    const int status = variable->readData(CDF_FLOAT);
    setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
    KERCHUNK_EXPECT((status == 0) == item.readable, "references with %s are %s", item.what, item.readable ? "not read" : "read");
    if (status == 0 && item.readable) {
      KERCHUNK_EXPECT(variable->getSize() == item.expected.size() && memcmp(variable->data, item.expected.data(), item.expected.size() * sizeof(float)) == 0, "references with %s give other data",
                      item.what);
      KERCHUNK_EXPECT(variable->getAttributeNE("_FillValue") != nullptr && variable->getAttributeNE("_FillValue")->getDataAt<float>(0) == -1, "the fill value is not the _FillValue");
    }
  }
  // An array of a type that is not supported is skipped, the others are read
  setWarningFunction(logNothing);
  writeFile(referencePath, makeReferences(R"("w/.zarray": "{\"shape\":[2],\"chunks\":[2],\"dtype\":\"<c16\",\"fill_value\":null,\"order\":\"C\",\"filters\":null,\"compressor\":null,\"zarr_format\":2}")",
                                          dtype, "null"));
  {
    CDFObject cdfObject;
    CDFKerchunkReader reader;
    cdfObject.attachCDFReader(&reader);
    KERCHUNK_EXPECT(cdfObject.open(referencePath.c_str()) == 0 && cdfObject.getVariableNE("v") != nullptr && cdfObject.getVariableNE("w") == nullptr, "an array of an unknown type is not skipped");
  }
  setWarningFunction(_printWarningStream);
  unlink(dataPath.c_str());
  unlink(referencePath.c_str());
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: references that do not match their file");
  }
  return failed;
}

/* A chunk that was read is not read again: it comes from the cache, also through another reference file */
static int testChunksAreReadOnce(const std::string &directory) {
  int failed = 0;
  const std::string dataPath = directory + "testkerchunk_cached.bin", referencePath = directory + "testkerchunk_cached.kerchunk.json";
  std::string data;
  for (int value = 10; value < 16; value++) {
    const float number = (float)value;
    data.append((const char *)&number, sizeof(number));
  }
  const std::string dtype = std::endian::native == std::endian::little ? "<f4" : ">f4";
  auto makeReferences = [&](const std::string &chunks) {
    return R"({".zgroup": "{\"zarr_format\":2}", "v/.zattrs": "{\"_ARRAY_DIMENSIONS\":[\"y\",\"x\"]}", "v/.zarray": "{\"shape\":[2,3],\"chunks\":[1,3],\"dtype\":\")" + dtype +
           R"(\",\"fill_value\":null,\"order\":\"C\",\"filters\":null,\"compressor\":null,\"zarr_format\":2}", )" + chunks + "}";
  };
  if (!writeFile(dataPath, data) || !writeFile(referencePath, makeReferences(R"("v/0.0": ["testkerchunk_cached.bin", 0, 12], "v/1.0": ["testkerchunk_cached.bin", 12, 12])"))) {
    CDBError("[FAILED] kerchunk: unable to write the files for the chunk cache");
    return 1;
  }
  KERCHUNK_EXPECT(readFloats(referencePath) == std::vector<float>({10, 11, 12, 13, 14, 15}), "the chunks are not read");
  // Without the file, the chunks come from the cache
  unlink(dataPath.c_str());
  KERCHUNK_EXPECT(readFloats(referencePath) == std::vector<float>({10, 11, 12, 13, 14, 15}), "the chunks are read again");
  // The cache knows the chunks by where they are in the file, not by the reference file: a reference file that is written
  // again with the same chunks in another order gets them from the cache too
  writeFile(referencePath, makeReferences(R"("v/0.0": ["testkerchunk_cached.bin", 12, 12], "v/1.0": ["testkerchunk_cached.bin", 0, 12])"));
  KERCHUNK_EXPECT(readFloats(referencePath) == std::vector<float>({13, 14, 15, 10, 11, 12}), "chunks in another order are not found in the cache");
  // ... and a chunk that was not read before is read from the file, which is gone now
  writeFile(referencePath, makeReferences(R"("v/0.0": ["testkerchunk_cached.bin", 4, 12], "v/1.0": ["testkerchunk_cached.bin", 12, 12])"));
  setErrorFunction(logNothing);
  setWarningFunction(logNothing);
  KERCHUNK_EXPECT(readFloats(referencePath).empty(), "a chunk that was never read comes from the cache");
  setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
  unlink(referencePath.c_str());
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: chunks are read once");
  }
  return failed;
}

/* Keeps the first error of calls to the NetCDF library */
struct NetCDFStatus {
  int status = NC_NOERR;
  void operator()(int result) {
    if (status == NC_NOERR) status = result;
  }
};

template <typename T> static std::vector<T> makeValues(size_t count, T first) {
  std::vector<T> values(count);
  std::iota(values.begin(), values.end(), first);
  return values;
}

/*
 * Writes a NetCDF4 file with what the writer of references has to handle: groups, chunks with deflate, shuffle and a
 * checksum, chunks that were never written, big endian numbers, compact storage, strings, and a variable with the name of a
 * dimension that it is not the coordinate of.
 *
 * @param mode NC_NETCDF4, with NC_NODIMSCALE_ATTACH for a file that says in another way which dimensions a variable has
 */
static bool writeNetCDF4File(const std::string &path, int mode) {
  NetCDFStatus check;
  int ncid, timeDim, yDim, xDim, stationDim, lengthDim, emptyDim, levelDim, varid, group, deepGroup;
  check(nc_create(path.c_str(), mode | NC_CLOBBER, &ncid));
  check(nc_def_dim(ncid, "time", NC_UNLIMITED, &timeDim));
  check(nc_def_dim(ncid, "y", 7, &yDim));
  check(nc_def_dim(ncid, "x", 9, &xDim));
  check(nc_def_dim(ncid, "station", 3, &stationDim));
  check(nc_def_dim(ncid, "length", 6, &lengthDim));
  check(nc_def_dim(ncid, "empty", NC_UNLIMITED, &emptyDim));

  const char *title = "Written by testkerchunk";
  const double doubles[] = {6378137.0, 298.257223563, -0.5};
  const float floats[] = {0.1f, 1e-7f};
  const int ints[] = {1, -2, 3};
  const long long large = 1234567890123LL;
  check(nc_put_att_text(ncid, NC_GLOBAL, "title", strlen(title), title));
  check(nc_put_att_double(ncid, NC_GLOBAL, "doubles", NC_DOUBLE, 3, doubles));
  check(nc_put_att_float(ncid, NC_GLOBAL, "floats", NC_FLOAT, 2, floats));
  check(nc_put_att_int(ncid, NC_GLOBAL, "ints", NC_INT, 3, ints));
  check(nc_put_att_longlong(ncid, NC_GLOBAL, "large", NC_INT64, 1, &large));
  check(nc_put_att_string(ncid, NC_GLOBAL, "string", 1, &title));

  const auto xValues = makeValues<double>(9, 3.5);
  const auto yValues = makeValues<float>(7, 50.25f);
  const auto timeValues = makeValues<double>(4, 100);
  check(nc_def_var(ncid, "x", NC_DOUBLE, 1, &xDim, &varid));
  check(nc_put_att_text(ncid, varid, "units", 12, "degrees_east"));
  check(nc_put_var_double(ncid, varid, xValues.data()));
  check(nc_def_var(ncid, "y", NC_FLOAT, 1, &yDim, &varid));
  check(nc_put_var_float(ncid, varid, yValues.data()));
  check(nc_def_var(ncid, "time", NC_DOUBLE, 1, &timeDim, &varid));
  check(nc_put_att_text(ncid, varid, "units", 31, "hours since 2024-06-01 00:00:00"));
  const size_t timeStart = 0, timeCount = 4;
  check(nc_put_vara_double(ncid, varid, &timeStart, &timeCount, timeValues.data()));

  // Chunks with a checksum, shuffle and deflate; the chunks of the third time are never written
  const int gridDims[] = {timeDim, yDim, xDim};
  const size_t fieldChunks[] = {1, 4, 5}, partialChunks[] = {2, 7, 9}, gridCount[] = {1, 7, 9};
  const float fieldFill = -1;
  check(nc_def_var(ncid, "field", NC_FLOAT, 3, gridDims, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_CHUNKED, fieldChunks));
  check(nc_def_var_deflate(ncid, varid, 1, 1, 3));
  check(nc_def_var_fletcher32(ncid, varid, NC_FLETCHER32));
  check(nc_put_att_float(ncid, varid, "_FillValue", NC_FLOAT, 1, &fieldFill));
  check(nc_put_att_float(ncid, varid, "valid_range", NC_FLOAT, 2, floats));
  for (const size_t time: {0, 1, 3}) {
    const size_t start[] = {time, 0, 0};
    const auto values = makeValues<float>(63, 1000.5f * (float)(time + 1));
    check(nc_put_vara_float(ncid, varid, start, gridCount, values.data()));
  }
  // Without a _FillValue, and written for the last time only: the other times read as the fill value of the NetCDF library
  check(nc_def_var(ncid, "partial", NC_SHORT, 3, gridDims, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_CHUNKED, partialChunks));
  {
    const size_t start[] = {3, 0, 0};
    const auto values = makeValues<short>(63, -30);
    check(nc_put_vara_short(ncid, varid, start, gridCount, values.data()));
  }

  const int planeDims[] = {yDim, xDim};
  const auto planeValues = makeValues<int>(63, -70000);
  check(nc_def_var(ncid, "big", NC_INT, 2, planeDims, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_CONTIGUOUS, nullptr));
  check(nc_def_var_endian(ncid, varid, NC_ENDIAN_BIG));
  check(nc_put_var_int(ncid, varid, planeValues.data()));
  const auto compactValues = makeValues<unsigned short>(9, 65000);
  check(nc_def_var(ncid, "compact", NC_USHORT, 1, &xDim, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_COMPACT, nullptr));
  check(nc_put_var_ushort(ncid, varid, compactValues.data()));

  // A variable without dimensions that is never written, like a grid mapping, and one that is
  const double constant = 2.5;
  check(nc_def_var(ncid, "never", NC_INT, 0, nullptr, &varid));
  check(nc_put_att_text(ncid, varid, "grid_mapping_name", 18, "latitude_longitude"));
  check(nc_put_att_double(ncid, varid, "semi_major_axis", NC_DOUBLE, 1, doubles));
  check(nc_def_var(ncid, "constant", NC_DOUBLE, 0, nullptr, &varid));
  check(nc_put_var_double(ncid, varid, &constant));

  const long long ids[] = {-9007199254740993LL, 0, 9007199254740993LL};
  const unsigned long long wide[] = {0, 1, 18446744073709551615ULL};
  const unsigned int unsignedInts[] = {0, 1, 4294967295U};
  const unsigned char unsignedBytes[] = {0, 128, 255};
  const signed char bytes[] = {-128, 0, 127};
  check(nc_def_var(ncid, "ids", NC_INT64, 1, &stationDim, &varid));
  check(nc_put_var_longlong(ncid, varid, ids));
  check(nc_def_var(ncid, "wide", NC_UINT64, 1, &stationDim, &varid));
  check(nc_put_var_ulonglong(ncid, varid, wide));
  check(nc_def_var(ncid, "unsigned_ints", NC_UINT, 1, &stationDim, &varid));
  check(nc_put_var_uint(ncid, varid, unsignedInts));
  check(nc_def_var(ncid, "unsigned_bytes", NC_UBYTE, 1, &stationDim, &varid));
  check(nc_put_var_uchar(ncid, varid, unsignedBytes));
  check(nc_def_var(ncid, "bytes", NC_BYTE, 1, &stationDim, &varid));
  check(nc_put_var_schar(ncid, varid, bytes));

  const char *names[] = {"De Bilt", "", "Vlissingen \xc3\xa9"};
  const int charDims[] = {stationDim, lengthDim};
  check(nc_def_var(ncid, "names", NC_STRING, 1, &stationDim, &varid));
  check(nc_put_var_string(ncid, varid, names));
  check(nc_def_var(ncid, "label", NC_STRING, 0, nullptr, &varid));
  check(nc_put_var_string(ncid, varid, &title));
  check(nc_def_var(ncid, "chars", NC_CHAR, 2, charDims, &varid));
  check(nc_put_var_text(ncid, varid, "first\0second\0third"));
  check(nc_def_var(ncid, "nothing", NC_FLOAT, 1, &emptyDim, &varid));
  // The NetCDF library stores this one under another name, because station is a dimension
  check(nc_def_var(ncid, "station", NC_INT, 1, &yDim, &varid));
  check(nc_put_var_int(ncid, varid, planeValues.data()));

  check(nc_def_grp(ncid, "forecast", &group));
  check(nc_put_att_text(group, NC_GLOBAL, "source", 5, "model"));
  check(nc_def_dim(group, "level", 2, &levelDim));
  const float levels[] = {850, 500};
  check(nc_def_var(group, "level", NC_FLOAT, 1, &levelDim, &varid));
  check(nc_put_var_float(group, varid, levels));
  const int levelDims[] = {levelDim, yDim, xDim};
  const size_t levelChunks[] = {1, 7, 9};
  const auto levelValues = makeValues<short>(126, 250);
  check(nc_def_var(group, "field", NC_SHORT, 3, levelDims, &varid));
  check(nc_def_var_chunking(group, varid, NC_CHUNKED, levelChunks));
  check(nc_def_var_deflate(group, varid, 0, 1, 1));
  check(nc_put_att_text(group, varid, "units", 1, "K"));
  check(nc_put_var_short(group, varid, levelValues.data()));
  check(nc_def_grp(group, "deep", &deepGroup));
  const double deepValues[] = {0.25, 0.75};
  check(nc_def_var(deepGroup, "weight", NC_DOUBLE, 1, &levelDim, &varid));
  check(nc_put_var_double(deepGroup, varid, deepValues));
  check(nc_close(ncid));
  if (check.status != NC_NOERR) {
    CDBError("[FAILED] kerchunk: unable to write %s: %s", path.c_str(), nc_strerror(check.status));
  }
  return check.status == NC_NOERR;
}

/*
 * Writes a NetCDF3 file in the classic format (mode 0), 64-bit offset (NC_64BIT_OFFSET) or 64-bit data (NC_64BIT_DATA). The
 * sizes are such that variables and records are padded to 4 bytes. With one record variable there is no padding of records.
 */
static bool writeNetCDF3File(const std::string &path, int mode, bool oneRecordVariable) {
  NetCDFStatus check;
  int ncid, timeDim, yDim, xDim, lengthDim;
  check(nc_create(path.c_str(), mode | NC_CLOBBER, &ncid));
  check(nc_def_dim(ncid, "time", NC_UNLIMITED, &timeDim));
  check(nc_def_dim(ncid, "y", 5, &yDim));
  check(nc_def_dim(ncid, "x", 7, &xDim));
  check(nc_def_dim(ncid, "length", 5, &lengthDim));
  const char *title = "Written by testkerchunk";
  const double doubles[] = {6378137.0, 298.257223563};
  const short shorts[] = {-3, 7, 11};
  check(nc_put_att_text(ncid, NC_GLOBAL, "title", strlen(title), title));
  check(nc_put_att_double(ncid, NC_GLOBAL, "doubles", NC_DOUBLE, 2, doubles));
  check(nc_put_att_short(ncid, NC_GLOBAL, "odd", NC_SHORT, 3, shorts));

  const int gridDims[] = {timeDim, yDim, xDim}, textDims[] = {timeDim, lengthDim};
  const short fill = -999;
  int xVar, flagVar, nameVar, scalarVar, timeVar = -1, valueVar, codeVar = -1, textVar = -1, wideVar = -1;
  check(nc_def_var(ncid, "x", NC_DOUBLE, 1, &xDim, &xVar));
  check(nc_put_att_text(ncid, xVar, "units", 1, "m"));
  check(nc_def_var(ncid, "flag", NC_BYTE, 1, &yDim, &flagVar));
  check(nc_def_var(ncid, "name", NC_CHAR, 1, &lengthDim, &nameVar));
  check(nc_def_var(ncid, "scalar", NC_INT, 0, nullptr, &scalarVar));
  check(nc_def_var(ncid, "value", NC_SHORT, 3, gridDims, &valueVar));
  check(nc_put_att_short(ncid, valueVar, "_FillValue", NC_SHORT, 1, &fill));
  check(nc_put_att_double(ncid, valueVar, "scale_factor", NC_DOUBLE, 1, doubles + 1));
  if (!oneRecordVariable) {
    check(nc_def_var(ncid, "time", NC_DOUBLE, 1, &timeDim, &timeVar));
    check(nc_def_var(ncid, "code", NC_BYTE, 1, &timeDim, &codeVar));
    check(nc_def_var(ncid, "text", NC_CHAR, 2, textDims, &textVar));
    if (mode == NC_64BIT_DATA) check(nc_def_var(ncid, "wide", NC_UINT64, 1, &timeDim, &wideVar));
  }
  check(nc_enddef(ncid));

  const auto xValues = makeValues<double>(7, 0.5);
  const signed char flags[] = {-1, 0, 1, 2, 3};
  const int scalar = 42;
  check(nc_put_var_double(ncid, xVar, xValues.data()));
  check(nc_put_var_schar(ncid, flagVar, flags));
  check(nc_put_var_text(ncid, nameVar, "abcde"));
  check(nc_put_var_int(ncid, scalarVar, &scalar));
  for (size_t time = 0; time < 3; time++) {
    const size_t start[] = {time, 0, 0}, count[] = {1, 5, 7}, textCount[] = {1, 5};
    const auto values = makeValues<short>(35, (short)(1000 * time));
    check(nc_put_vara_short(ncid, valueVar, start, count, values.data()));
    if (oneRecordVariable) continue;
    const double hours = 6.0 * (double)time;
    const signed char code = (signed char)(time + 65);
    const unsigned long long wide = 18446744073709551615ULL - time;
    const std::string text = std::string(5, (char)('a' + time));
    check(nc_put_vara_double(ncid, timeVar, start, count, &hours));
    check(nc_put_vara_schar(ncid, codeVar, start, count, &code));
    check(nc_put_vara_text(ncid, textVar, start, textCount, text.c_str()));
    if (wideVar >= 0) check(nc_put_vara_ulonglong(ncid, wideVar, start, count, &wide));
  }
  check(nc_close(ncid));
  if (check.status != NC_NOERR) {
    CDBError("[FAILED] kerchunk: unable to write %s: %s", path.c_str(), nc_strerror(check.status));
  }
  return check.status == NC_NOERR;
}

/* Writes a NetCDF4 file with what the writer of references refuses or writes in a special way */
static bool writeSpecialNetCDF4File(const std::string &path, bool withCompoundVariable) {
  NetCDFStatus check;
  int ncid, xDim, varid;
  check(nc_create(path.c_str(), NC_NETCDF4 | NC_CLOBBER, &ncid));
  check(nc_def_dim(ncid, "x", 4, &xDim));
  const float fill = NAN, values[] = {1.5f, NAN, 2.5f, 3.5f};
  const double limits[] = {NAN, INFINITY, -INFINITY, 1e300};
  check(nc_def_var(ncid, "x", NC_FLOAT, 1, &xDim, &varid));
  check(nc_put_att_float(ncid, varid, "_FillValue", NC_FLOAT, 1, &fill));
  check(nc_put_att_double(ncid, varid, "limits", NC_DOUBLE, 4, limits));
  check(nc_put_att_text(ncid, varid, "not_utf8", 3,
                        "a\xff"
                        "b"));
  check(nc_put_var_float(ncid, varid, values));
  // A variable that has less records than another: it is as long as the dimension, and reads as its fill value from where it ends
  int timeDim;
  const size_t start = 0, wholeCount = 5, briefCount = 2, chunkSize = 2;
  const int records[] = {1, 2, 3, 4, 5};
  check(nc_def_dim(ncid, "time", NC_UNLIMITED, &timeDim));
  check(nc_def_var(ncid, "whole", NC_INT, 1, &timeDim, &varid));
  check(nc_put_vara_int(ncid, varid, &start, &wholeCount, records));
  check(nc_def_var(ncid, "brief", NC_INT, 1, &timeDim, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_CHUNKED, &chunkSize));
  check(nc_put_vara_int(ncid, varid, &start, &briefCount, records));
  if (withCompoundVariable) {
    struct Pair {
      int a;
      float b;
    };
    nc_type pairType;
    const Pair pairs[4] = {{1, 1.5f}, {2, 2.5f}, {3, 3.5f}, {4, 4.5f}};
    check(nc_def_compound(ncid, sizeof(Pair), "pair", &pairType));
    check(nc_insert_compound(ncid, pairType, "a", offsetof(Pair, a), NC_INT));
    check(nc_insert_compound(ncid, pairType, "b", offsetof(Pair, b), NC_FLOAT));
    check(nc_def_var(ncid, "pairs", pairType, 1, &xDim, &varid));
    check(nc_put_var(ncid, varid, pairs));
  }
  check(nc_close(ncid));
  if (check.status != NC_NOERR) {
    CDBError("[FAILED] kerchunk: unable to write %s: %s", path.c_str(), nc_strerror(check.status));
  }
  return check.status == NC_NOERR;
}

/* The number of chunks of the variable that writeManyChunksFile writes */
static const size_t MANY_CHUNKS = 2000;

/*
 * Writes a NetCDF4 file with a variable of 2000 chunks. The index of its chunks is a tree with tens of nodes that are spread
 * over the file, where a variable with a few chunks has one node.
 */
static bool writeManyChunksFile(const std::string &path) {
  NetCDFStatus check;
  int ncid, dims[3], varid;
  const size_t chunkSizes[] = {1, 4, 4};
  check(nc_create(path.c_str(), NC_NETCDF4 | NC_CLOBBER, &ncid));
  check(nc_def_dim(ncid, "time", MANY_CHUNKS, &dims[0]));
  check(nc_def_dim(ncid, "y", 4, &dims[1]));
  check(nc_def_dim(ncid, "x", 4, &dims[2]));
  check(nc_def_var(ncid, "many", NC_FLOAT, 3, dims, &varid));
  check(nc_def_var_chunking(ncid, varid, NC_CHUNKED, chunkSizes));
  check(nc_put_var_float(ncid, varid, makeValues<float>(MANY_CHUNKS * 16, 0.5f).data()));
  check(nc_close(ncid));
  if (check.status != NC_NOERR) {
    CDBError("[FAILED] kerchunk: unable to write %s: %s", path.c_str(), nc_strerror(check.status));
  }
  return check.status == NC_NOERR;
}

/*
 * Writes a HDF5 file with the HDF5 library, so without what the NetCDF library adds to say which dimensions a dataset has.
 * The NetCDF library then makes dimensions by length (phony_dim_<number>), and the references have to have the same.
 *
 * @param withListOfTexts With an attribute that is a list of texts. The reader of references reads such an attribute as one
 * text, where the NetCDF library gives strings, so a file with it does not compare as the same.
 */
static bool writeHdf5File(const std::string &path, bool withListOfTexts) {
  const hid_t file = H5Fcreate(path.c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
  if (file < 0) return false;
  bool isWritten = true;
  const auto check = [&isWritten](herr_t status) { isWritten = isWritten && status >= 0; };
  const auto writeDataset = [&](hid_t location, const char *name, hid_t type, hid_t memoryType, const std::vector<hsize_t> &shape, const void *data, hid_t createProperties) {
    const hid_t space = H5Screate_simple((int)shape.size(), shape.data(), nullptr);
    const hid_t dataset = H5Dcreate2(location, name, type, space, H5P_DEFAULT, createProperties, H5P_DEFAULT);
    check(dataset);
    if (data != nullptr) check(H5Dwrite(dataset, memoryType, H5S_ALL, H5S_ALL, H5P_DEFAULT, data));
    H5Sclose(space);
    return dataset;
  };
  const auto writeTextAttribute = [&](hid_t location, const char *name, const char *text, size_t size, const std::vector<hsize_t> &shape) {
    const hid_t type = H5Tcopy(H5T_C_S1), space = shape.empty() ? H5Screate(H5S_SCALAR) : H5Screate_simple((int)shape.size(), shape.data(), nullptr);
    check(H5Tset_size(type, size));
    const hid_t attribute = H5Acreate2(location, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    check(attribute);
    check(H5Awrite(attribute, type, text));
    H5Aclose(attribute);
    H5Sclose(space);
    H5Tclose(type);
  };

  const std::vector<int> ints = makeValues<int>(16, -3);
  const std::vector<double> doubles = makeValues<double>(24, 0.25);
  const std::vector<unsigned char> bytes = makeValues<unsigned char>(6, 1);
  // Two dimensions of the same length are two dimensions; the dimensions of a group are not those of another group
  H5Dclose(writeDataset(file, "square", H5T_STD_I32LE, H5T_NATIVE_INT, {4, 4}, ints.data(), H5P_DEFAULT));
  const hid_t chunked = H5Pcreate(H5P_DATASET_CREATE);
  const hsize_t chunkSizes[] = {2, 3};
  check(H5Pset_chunk(chunked, 2, chunkSizes));
  check(H5Pset_deflate(chunked, 4));
  const hid_t grid = writeDataset(file, "grid", H5T_IEEE_F64BE, H5T_NATIVE_DOUBLE, {4, 6}, doubles.data(), chunked);
  // A text is padded to the size of its type
  writeTextAttribute(grid, "text", "fixed\0\0", 8, {});
  if (withListOfTexts) writeTextAttribute(grid, "texts", "one\0two\0", 4, {2});
  const float scale[] = {0.5f, 2.5f};
  const hsize_t two = 2;
  const hid_t scaleSpace = H5Screate_simple(1, &two, nullptr), scaleAttribute = H5Acreate2(grid, "scale", H5T_IEEE_F32LE, scaleSpace, H5P_DEFAULT, H5P_DEFAULT);
  check(H5Awrite(scaleAttribute, H5T_NATIVE_FLOAT, scale));
  H5Aclose(scaleAttribute);
  H5Sclose(scaleSpace);
  H5Dclose(grid);
  // The NetCDF library does not show a dataset of this type
  H5Dclose(writeDataset(file, "bits", H5T_STD_B8LE, H5T_NATIVE_B8, {6}, bytes.data(), H5P_DEFAULT));
  const hid_t group = H5Gcreate2(file, "inner", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
  check(group);
  writeTextAttribute(group, "what", "a group", 7, {});
  H5Dclose(writeDataset(group, "row", H5T_STD_U8LE, H5T_NATIVE_UCHAR, {6}, bytes.data(), H5P_DEFAULT));
  H5Dclose(writeDataset(group, "block", H5T_STD_I32LE, H5T_NATIVE_INT, {4, 4}, ints.data(), H5P_DEFAULT));
  H5Gclose(group);
  H5Pclose(chunked);
  check(H5Fclose(file));
  if (!isWritten) {
    CDBError("[FAILED] kerchunk: unable to write %s", path.c_str());
  }
  return isWritten;
}

/* Reading a file in blocks: what is read, and how often */
static int testBufferedFile(const std::string &directory) {
  int failed = 0;
  const std::string path = directory + "testkerchunk_buffered.bin", emptyPath = directory + "testkerchunk_empty.bin";
  std::string content;
  for (int index = 0; index < 100000; index++) content += (char)(index * 131 % 253);
  if (!writeFile(path, content) || !writeFile(emptyPath, "")) {
    CDBError("[FAILED] objectstore: unable to write %s", path.c_str());
    return 1;
  }
  const auto readsTheSame = [&content](ObjectStore::BufferedFile &file, uint64_t offset, uint64_t length) {
    std::string data(length, '?');
    return file.read(offset, length, data.data()) == 0 && data == content.substr(offset, length);
  };

  // Blocks of 1000 bytes; the first read has four
  ObjectStore::BufferedFile file(1000);
  KERCHUNK_EXPECT(file.open(path, "") == 0 && file.getSize() == content.size(), "a file is not opened, or has size %lu", (size_t)file.getSize());
  KERCHUNK_EXPECT(file.getNumberOfReads() == 1 && file.getNumberOfBytesRead() == 4000, "opening a file read %lu bytes", (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 0, 8) && readsTheSame(file, 3990, 10) && file.getNumberOfReads() == 1, "what was read when opening is read again");
  // Reading on reads twice as much every time; somewhere else, the block that is asked
  KERCHUNK_EXPECT(readsTheSame(file, 3995, 10) && file.getNumberOfReads() == 2 && file.getNumberOfBytesRead() == 12000, "reading on read %lu bytes", (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 12000, 1) && file.getNumberOfReads() == 3 && file.getNumberOfBytesRead() == 28000, "reading on again read %lu bytes", (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 50500, 10) && file.getNumberOfReads() == 4 && file.getNumberOfBytesRead() == 29000, "a read somewhere else read %lu bytes", (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 60999, 3002) && file.getNumberOfReads() == 5 && file.getNumberOfBytesRead() == 34000, "a read over five blocks read %lu bytes",
                  (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 49990, 2000) && file.getNumberOfReads() == 6 && file.getNumberOfBytesRead() == 36000, "a read around a block that is there read %lu bytes",
                  (size_t)file.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(file, 99990, 10) && readsTheSame(file, 100000, 0) && readsTheSame(file, 0, 100000), "the end of a file, or all of it, is not read");
  // Reading ahead: the blocks of all offsets with one read, and nothing for what is there or beyond the end
  ObjectStore::BufferedFile ahead(1000);
  KERCHUNK_EXPECT(ahead.open(path, "") == 0 && ahead.prefetch({70000, 80999, 90000, 100, 99999, 200000}, 100) == 0, "reading ahead failed");
  KERCHUNK_EXPECT(ahead.getNumberOfReads() == 2 && ahead.getNumberOfBytesRead() == 9000, "reading ahead read %lu bytes", (size_t)ahead.getNumberOfBytesRead());
  KERCHUNK_EXPECT(readsTheSame(ahead, 70050, 50) && readsTheSame(ahead, 80990, 1010) && readsTheSame(ahead, 99000, 1000) && ahead.getNumberOfReads() == 2, "what was read ahead is read again");

  ObjectStore::BufferedFile empty, whole(1000000);
  KERCHUNK_EXPECT(empty.open(emptyPath, "") == 0 && empty.getSize() == 0 && empty.read(0, 0, nullptr) == 0, "a file without bytes is not opened");
  KERCHUNK_EXPECT(whole.open(path, "") == 0 && readsTheSame(whole, 0, 100000) && whole.getNumberOfReads() == 1, "a file that is smaller than a block is not read at once");
  std::string start;
  uint64_t size = 0;
  KERCHUNK_EXPECT(ObjectStore::readStart({path, 0, 10, ""}, start, size) == 0 && start == content.substr(0, 10) && size == content.size(), "the start of a file is not read");
  KERCHUNK_EXPECT(ObjectStore::readStart({path, 0, 200000, ""}, start, size) == 0 && start == content && size == content.size(), "the start of a small file is not the file");

  setErrorFunction(logNothing);
  setWarningFunction(logNothing);
  char byte;
  KERCHUNK_EXPECT(file.read(99995, 10, &byte) != 0 && file.read(100001, 0, &byte) != 0, "bytes beyond the end of a file are read");
  ObjectStore::BufferedFile missing;
  KERCHUNK_EXPECT(missing.open(path + ".missing", "") != 0 && missing.read(0, 1, &byte) != 0, "a file that does not exist is opened");
  KERCHUNK_EXPECT(ObjectStore::readStart({path, 0, 0, ""}, start, size) != 0 && ObjectStore::readStart({directory, 0, 10, ""}, start, size) != 0, "the start of nothing, or of a directory, is read");
  setErrorFunction(_printErrorStream);
  setWarningFunction(_printWarningStream);
  unlink(path.c_str());
  unlink(emptyPath.c_str());
  if (failed == 0) {
    CDBDebug("[OK] objectstore: files read in blocks");
  }
  return failed;
}

/*
 * The HDF5 library reading through a BufferedFile. The index of the chunks of a variable with many chunks has tens of nodes;
 * they have to be read ahead, at once, and not one by one.
 */
static int testHdf5Driver(const std::string &directory) {
  int failed = 0;
  const std::string path = directory + "testkerchunk_driver.nc";
  if (!writeManyChunksFile(path)) return 1;
  // Small blocks, so that every node of the index is in blocks of its own
  ObjectStore::BufferedFile file(512);
  hsize_t numChunks = 0;
  haddr_t address = HADDR_UNDEF;
  hsize_t size = 0;
  bool isRead = file.open(path, "") == 0;
  const hid_t hdf5File = isRead ? ObjectStore::openHdf5File(file) : -1;
  const hid_t dataset = hdf5File >= 0 ? H5Dopen2(hdf5File, "/many", H5P_DEFAULT) : -1;
  const size_t readsBefore = file.getNumberOfReads();
  const hsize_t lastChunk[] = {MANY_CHUNKS - 1, 0, 0};
  isRead = dataset >= 0 && H5Dget_num_chunks(dataset, H5S_ALL, &numChunks) >= 0 && H5Dget_chunk_info_by_coord(dataset, lastChunk, nullptr, &address, &size) >= 0;
  const size_t readsOfIndex = file.getNumberOfReads() - readsBefore;
  KERCHUNK_EXPECT(isRead && numChunks == MANY_CHUNKS && size == 64, "the chunks of a HDF5 file are not read through a file in blocks: %lu chunks", (size_t)numChunks);
  float values[16] = {};
  KERCHUNK_EXPECT(isRead && file.read(address, size, (char *)values) == 0 && values[0] == (MANY_CHUNKS - 1) * 16 + 0.5f && values[15] == MANY_CHUNKS * 16 - 0.5f,
                  "the last chunk is not where the HDF5 library says it is");
  // Without reading ahead this is a read per node: more than thirty
  KERCHUNK_EXPECT(readsOfIndex >= 1 && readsOfIndex <= 4, "the index of %lu chunks was read with %lu reads", MANY_CHUNKS, readsOfIndex);
  KERCHUNK_EXPECT(file.getNumberOfBytesRead() < file.getSize(), "the whole file was read: %lu of %lu bytes", (size_t)file.getNumberOfBytesRead(), (size_t)file.getSize());
  if (dataset >= 0) H5Dclose(dataset);
  if (hdf5File >= 0) H5Fclose(hdf5File);
  unlink(path.c_str());
  if (failed == 0) {
    CDBDebug("[OK] objectstore: the HDF5 library reads a file in blocks (%lu reads for the index of %lu chunks)", readsOfIndex, MANY_CHUNKS);
  }
  return failed;
}

static std::string readFile(const std::string &path) {
  std::string content;
  FILE *file = fopen(path.c_str(), "rb");
  if (file == nullptr) return content;
  char buffer[65536];
  size_t numRead;
  while ((numRead = fread(buffer, 1, sizeof(buffer), file)) > 0) content.append(buffer, numRead);
  fclose(file);
  return content;
}

/*
 * The writer of references (anydump -kerchunk): what it writes for a NetCDF file is read back, and has to be the same as what
 * the NetCDF library reads from the file. Nothing may be left out or differ.
 *
 * @param dataDirectory The test data of the repository, or empty when it is not there
 */
static int testWriter(const std::string &directory, const std::string &dataDirectory) {
  int failed = 0;
  std::vector<std::string> written;
  // The variables that are small enough go in the reference file: none of them, some of them, all of them
  const std::vector<size_t> inlineThresholds = {0, 300, 1000000};
  const auto writeAndCompare = [&](const std::string &netcdfFile, const std::string &name, const std::string &location) {
    for (const size_t inlineThreshold: inlineThresholds) {
      const std::string referenceFile = directory + name + "." + std::to_string(inlineThreshold) + ".kerchunk.json";
      const std::string problem = Kerchunk::writeReferenceFile(netcdfFile, {location, inlineThreshold}, referenceFile);
      written.push_back(referenceFile);
      KERCHUNK_EXPECT(problem.empty(), "unable to write references for %s: %s", netcdfFile.c_str(), problem.c_str());
      if (!problem.empty()) continue;
      failed += compareWithNetCDF(netcdfFile, referenceFile, false);
      // Without a threshold, only what cannot be pointed to is in the reference file; with a large one, everything is
      const std::string references = readFile(referenceFile);
      const bool hasPointers = references.find("\":[\"") != std::string::npos;
      KERCHUNK_EXPECT(hasPointers || inlineThreshold != 0, "%s: references without a threshold do not point to chunks in the NetCDF file", name.c_str());
      KERCHUNK_EXPECT(!hasPointers || inlineThreshold != 1000000, "%s: references with a large threshold point to chunks in the NetCDF file", name.c_str());
    }
  };

  // The test files of the repository, with the path of the NetCDF file as its location
  if (!dataDirectory.empty()) {
    writeAndCompare(dataDirectory + "netcdf/kerchunktest_netcdf4.nc", "writer_repository_netcdf4", "");
    writeAndCompare(dataDirectory + "netcdf/kerchunktest_classic.nc", "writer_repository_classic", "");
  }

  // Files that are written here, with a location relative to the reference file
  struct TestFile {
    std::string name;
    std::function<bool(const std::string &)> write;
  };
  const std::vector<TestFile> testFiles = {
      {"writer_netcdf4.nc", [](const std::string &path) { return writeNetCDF4File(path, NC_NETCDF4); }},
#ifdef NC_NODIMSCALE_ATTACH
      // The dimensions of all variables are in _Netcdf4Coordinates, and not in DIMENSION_LIST
      {"writer_netcdf4_no_scales.nc", [](const std::string &path) { return writeNetCDF4File(path, NC_NETCDF4 | NC_NODIMSCALE_ATTACH); }},
#endif
      {"writer_many_chunks.nc", writeManyChunksFile},
      // Not written by the NetCDF library: no dimensions, and types of attributes that the NetCDF library does not write
      {"writer_hdf5.h5", [](const std::string &path) { return writeHdf5File(path, false); }},
      {"writer_classic.nc", [](const std::string &path) { return writeNetCDF3File(path, 0, false); }},
      {"writer_64bit_offset.nc", [](const std::string &path) { return writeNetCDF3File(path, NC_64BIT_OFFSET, false); }},
      {"writer_64bit_data.nc", [](const std::string &path) { return writeNetCDF3File(path, NC_64BIT_DATA, false); }},
      {"writer_one_record_variable.nc", [](const std::string &path) { return writeNetCDF3File(path, 0, true); }},
  };
  // A dataset with a type that NetCDF does not have is left out with a warning
  setWarningFunction(logNothing);
  for (const auto &testFile: testFiles) {
    const std::string netcdfFile = directory + testFile.name;
    written.push_back(netcdfFile);
    if (!testFile.write(netcdfFile)) {
      failed++;
      continue;
    }
    writeAndCompare(netcdfFile, testFile.name, testFile.name);
  }
  setWarningFunction(_printWarningStream);

  // A HDF5 file that was not written by the NetCDF library gets the dimensions that the NetCDF library makes for it: by
  // length, first for the groups in a group, and two dimensions of a variable are never the same one
  {
    const std::string hdf5File = directory + "writer_hdf5_texts.h5";
    written.push_back(hdf5File);
    std::string references;
    setWarningFunction(logNothing);
    const std::string problem = writeHdf5File(hdf5File, true) ? Kerchunk::createReferences(hdf5File, {"writer_hdf5_texts.h5", 0}, references) : "the file is not written";
    setWarningFunction(_printWarningStream);
    KERCHUNK_EXPECT(problem.empty(), "unable to make references: %s", problem.c_str());
    const auto has = [&references](const std::string &text) { return references.find(text) != std::string::npos; };
    KERCHUNK_EXPECT(has(R"("square/.zattrs":"{\"_ARRAY_DIMENSIONS\":[\"phony_dim_3\",\"phony_dim_5\"]}")"), "the dimensions of square are not as expected");
    KERCHUNK_EXPECT(has(R"("grid/.zattrs":"{\"_ARRAY_DIMENSIONS\":[\"phony_dim_3\",\"phony_dim_4\"],\"text\":\"fixed\",\"texts\":[\"one\",\"two\"],\"scale\":[0.5,2.5]}")"),
                    "the attributes of grid are not as expected");
    KERCHUNK_EXPECT(has(R"("inner/block/.zattrs":"{\"_ARRAY_DIMENSIONS\":[\"phony_dim_0\",\"phony_dim_1\"]}")") && has(R"("inner/.zattrs":"{\"what\":\"a group\"}")"), "the group is not as expected");
    KERCHUNK_EXPECT(has(R"("grid/1.1":[)") && has(R"(\"dtype\":\">f8\")") && !has("bits/"), "the datasets are not as expected");
  }

  // A NetCDF3 file of which the header does not say how many records there are: as many as the file has
  {
    const std::string classicFile = directory + "writer_classic.nc", noCountFile = directory + "writer_no_count.nc";
    written.push_back(noCountFile);
    std::string content = readFile(classicFile), expected, references;
    content.replace(4, 4, "\xff\xff\xff\xff");
    const bool isMade = writeFile(noCountFile, content) && Kerchunk::createReferences(classicFile, {"file.nc", 300}, expected).empty();
    const std::string problem = Kerchunk::createReferences(noCountFile, {"file.nc", 300}, references);
    KERCHUNK_EXPECT(isMade && problem.empty() && references == expected, "a NetCDF3 file without the number of records does not give the same references: %s", problem.c_str());
  }

  // What is in the reference file of the NetCDF4 file
  {
    std::string references;
    const std::string problem = Kerchunk::createReferences(directory + "writer_netcdf4.nc", {"https://example.test/bucket/file.nc", 0}, references);
    KERCHUNK_EXPECT(problem.empty(), "unable to make references: %s", problem.c_str());
    const auto has = [&references](const std::string &text) { return references.find(text) != std::string::npos; };
    KERCHUNK_EXPECT(has(R"("x/0":["https://example.test/bucket/file.nc",)"), "the location is not in the references");
    // The filters are in the order of the file: the NetCDF library puts the checksum first
    KERCHUNK_EXPECT(has(R"(\"filters\":[{\"id\":\"fletcher32\"},{\"id\":\"shuffle\",\"elementsize\":4},{\"id\":\"zlib\",\"level\":3}])"), "the filters of field are not as expected");
    // The _FillValue is the fill value of the array, not an attribute
    KERCHUNK_EXPECT(has(R"("field/.zarray":"{\"shape\":[4,7,9],\"chunks\":[1,4,5],\"dtype\":\"<f4\",\"fill_value\":-1.0,)"), "the array of field is not as expected");
    KERCHUNK_EXPECT(has(R"("field/.zattrs":"{\"_ARRAY_DIMENSIONS\":[\"time\",\"y\",\"x\"],\"valid_range\":[0.1,1e-07]}")"), "the attributes of field are not as expected");
    // The chunks of the third time were never written
    KERCHUNK_EXPECT(has(R"("field/1.1.1":[)") && has(R"("field/3.0.0":[)") && !has(R"("field/2.)"), "the chunks of field are not as expected");
    // Without a _FillValue, chunks that are not there get the fill value of the storage
    KERCHUNK_EXPECT(has(R"("partial/.zarray":"{\"shape\":[4,7,9],\"chunks\":[2,7,9],\"dtype\":\"<i2\",\"fill_value\":-32767,)"), "the array of partial is not as expected");
    KERCHUNK_EXPECT(has(R"("partial/1.0.0":[)") && !has(R"("partial/0.0.0")"), "the chunks of partial are not as expected");
    KERCHUNK_EXPECT(has(R"("big/.zarray":"{\"shape\":[7,9],\"chunks\":[7,9],\"dtype\":\">i4\",\"fill_value\":null,)"), "the array of big is not as expected");
    // What cannot be pointed to is in the reference file, whatever the threshold
    KERCHUNK_EXPECT(has(R"("compact/0":"base64:)") && has(R"("names/0":"base64:)") && has(R"("label/0":"base64:)"), "compact data and strings are not in the references");
    KERCHUNK_EXPECT(has(R"("never/.zarray":"{\"shape\":[],\"chunks\":[],\"dtype\":\"<i4\",\"fill_value\":-2147483647,)") && !has(R"("never/0")"),
                    "the variable that was never written is not as expected");
    KERCHUNK_EXPECT(has(R"("forecast/.zgroup")") && has(R"("forecast/.zattrs":"{\"source\":\"model\"}")") && has(R"("forecast/deep/weight/0":[)"), "the groups are not as expected");
    KERCHUNK_EXPECT(has(R"(\"doubles\":[6378137.0,298.257223563,-0.5],\"floats\":[0.1,1e-07],\"ints\":[1,-2,3],\"large\":1234567890123,)"), "the attributes of the file are not as expected");
  }

  // NaN and infinity, text that is not UTF-8, and what is refused
  {
    const std::string specialFile = directory + "writer_special.nc", compoundFile = directory + "writer_compound.nc", textFile = directory + "writer_text.nc";
    written.insert(written.end(), {specialFile, compoundFile, textFile});
    std::string references, problem;
    if (!writeSpecialNetCDF4File(specialFile, false) || !writeSpecialNetCDF4File(compoundFile, true) || !writeFile(textFile, "This is not a NetCDF file")) {
      failed++;
    } else {
      problem = Kerchunk::createReferences(specialFile, {"writer_special.nc", 0}, references);
      KERCHUNK_EXPECT(problem.empty(), "unable to make references: %s", problem.c_str());
      KERCHUNK_EXPECT(references.find(R"(\"fill_value\":\"NaN\")") != std::string::npos, "a _FillValue of NaN is not written as the fill value NaN");
      KERCHUNK_EXPECT(references.find(R"(\"limits\":[NaN,Infinity,-Infinity,1e+300])") != std::string::npos, "NaN and infinity are not written like kerchunk writes them");
      KERCHUNK_EXPECT(references.find("\\\"not_utf8\\\":\\\"a\xef\xbf\xbd"
                                      "b\\\"") != std::string::npos,
                      "text that is not UTF-8 is not replaced");
      Kerchunk::References parsed;
      KERCHUNK_EXPECT(parse(references, directory + "writer_special.kerchunk.json", parsed) == 0, "the references with NaN cannot be read");
      // An unlimited dimension is as long as the longest variable that has it
      const bool isLong = references.find(R"("brief/.zarray":"{\"shape\":[5],\"chunks\":[2],\"dtype\":\"<i4\",\"fill_value\":-2147483647,)") != std::string::npos;
      KERCHUNK_EXPECT(isLong && references.find("\"brief/0\":[") != std::string::npos && references.find("\"brief/1\"") == std::string::npos,
                      "a variable that is shorter than its unlimited dimension is not as expected");

      problem = Kerchunk::createReferences(compoundFile, {}, references);
      KERCHUNK_EXPECT(problem.find("variable [pairs] has a user-defined type") != std::string::npos, "a compound variable gives [%s]", problem.c_str());
      problem = Kerchunk::createReferences(textFile, {}, references);
      KERCHUNK_EXPECT(problem.find("as a NetCDF file") != std::string::npos, "a file that is not NetCDF gives [%s]", problem.c_str());
      problem = Kerchunk::createReferences(directory + "writer_not_there.nc", {}, references);
      KERCHUNK_EXPECT(problem.find("is not a file on disk") != std::string::npos, "a file that is not there gives [%s]", problem.c_str());
      problem = Kerchunk::createReferences("ftp://example.test/file.nc", {}, references);
      KERCHUNK_EXPECT(problem.find("only http, https, s3 and file locations are supported") != std::string::npos, "a file over ftp gives [%s]", problem.c_str());
      // A file:// location is read like a path, and is where the references point to
      problem = Kerchunk::createReferences("file://" + specialFile, {"", 0}, references);
      KERCHUNK_EXPECT(problem.empty() && references.find("\"x/0\":[\"file://" + specialFile + "\",") != std::string::npos, "a file:// location gives [%s]", problem.c_str());
      // A reference file that cannot be written leaves nothing behind
      problem = Kerchunk::writeReferenceFile(specialFile, {}, directory + "not_there/writer.kerchunk.json");
      KERCHUNK_EXPECT(problem.find("unable to write") != std::string::npos, "a reference file that cannot be written gives [%s]", problem.c_str());
    }
  }

  for (const auto &file: written) unlink(file.c_str());
  if (failed == 0) {
    CDBDebug("[OK] kerchunk: the references that are written for NetCDF files read the same as the files");
  }
  return failed;
}

int main(int argc, char **argv) {
  int failed = 0;
  if (argc > 1) {
    // Compare the given NetCDF files with the given reference files
    if (argc % 2 != 1) {
      printf("Usage: %s <file.nc> <references.json> [<file.nc> <references.json> ...]\n", argv[0]);
      return 2;
    }
    for (int argument = 1; argument + 1 < argc; argument += 2) failed += compareWithNetCDF(argv[argument], argv[argument + 1], true);
    CTime::cleanInstances();
    return failed == 0 ? 0 : 1;
  }

  failed += testLocations();
  failed += testReferenceFiles();
  failed += testCodecs();
  failed += testChunkCache();
  failed += testChunkCacheSize();
  failed += testS3Credentials();

  char temporary[] = "/tmp/testkerchunk_XXXXXX";
  if (mkdtemp(temporary) == nullptr) {
    CDBError("[FAILED] kerchunk: unable to make a temporary directory");
    return 1;
  }
  const std::string temporaryDirectory = std::string(temporary) + "/";
  failed += testByteRanges(temporaryDirectory);
  failed += testBufferedFile(temporaryDirectory);
  failed += testHdf5Driver(temporaryDirectory);
  failed += testDamagedReferences(temporaryDirectory);
  failed += testChunksAreReadOnce(temporaryDirectory);

  // The test data is in the data directory of the repository, which the Docker build does not have. It is written by
  // data/datasets/kerchunk/create_kerchunk_test_data.py
  const std::string directory = "../data/datasets/kerchunk/";
  struct TestFile {
    const char *netcdf, *references;
    bool lenient, needsBlosc;
    std::set<std::string> notInReferences;
  };
  const std::vector<TestFile> testFiles = {
      // The NetCDF3 scanner of kerchunk writes all attributes as text, and compresses the small arrays that it puts in the reference file with blosc
      {"netcdf/kerchunktest_classic.nc", "references_kerchunk/kerchunktest_classic.nc.kerchunk.json", true, true, {}},
      // kerchunk 0.2 leaves out variables with checksums (fletcher32)
      {"netcdf/kerchunktest_netcdf4.nc", "references_kerchunk/kerchunktest_netcdf4.nc.kerchunk.json", false, false, {"checked"}},
      {"netcdf/kerchunktest_classic.nc", "references_virtualizarr/kerchunktest_classic.nc.json", false, false, {}},
      {"netcdf/kerchunktest_netcdf4.nc", "references_virtualizarr/kerchunktest_netcdf4.nc.json", false, false, {}},
  };
  std::vector<Kerchunk::DecodeStep> steps;
  const bool hasBlosc = Kerchunk::getDecodeSteps(nlohmann::ordered_json::parse(R"({"id": "blosc"})"), nullptr, steps).empty();
  const bool hasTestData = access((directory + testFiles[0].netcdf).c_str(), R_OK) == 0;
  failed += testWriter(temporaryDirectory, hasTestData ? directory : "");
  rmdir(temporary);
  if (hasTestData) {
    for (const auto &testFile: testFiles) {
      if (testFile.needsBlosc && !hasBlosc) {
        CDBDebug("[SKIPPED] kerchunk: %s, adaguc-server was built without blosc", testFile.references);
        continue;
      }
      failed += compareWithNetCDF(directory + testFile.netcdf, directory + testFile.references, testFile.lenient, testFile.notInReferences);
    }
  } else {
    CDBDebug("[SKIPPED] kerchunk: comparing reference files with their NetCDF files, %s is not there", directory.c_str());
  }
  CTime::cleanInstances();

  if (failed != 0) {
    CDBError("[FAILED] kerchunk: %d checks failed", failed);
    return 1;
  }
  CDBDebug("[OK] kerchunk: all tests passed");
  return 0;
}
