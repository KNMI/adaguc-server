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
#include "objectstore/ByteRangeReader.h"
#include "kerchunk/KerchunkChunkCache.h"
#include "kerchunk/KerchunkCodecs.h"
#include "kerchunk/KerchunkReferences.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
  failed += testDamagedReferences(temporaryDirectory);
  failed += testChunksAreReadOnce(temporaryDirectory);
  rmdir(temporary);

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
  if (access((directory + testFiles[0].netcdf).c_str(), R_OK) == 0) {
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
