/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  ADAGUC OGC Server
 * Author:   Maarten Plieger, plieger "at" knmi.nl, GST - GeoSpatialTeam KNMI
 * Date:     2026-09-10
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

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "CDebugger.h"
#include "CCDFDataModel.h"
#include "CCDFNetCDFIO.h"
#include "CCDFZarrIO.h"
#include "zarr/ZarrCodecs.h"
#include "CTime.h"
#include "CCDFDataModel.h"
#include "utils.h"

int testCTimeInit(CDF::Variable *testVar, const char *testDate) {
  CTime *testTime = CTime::GetCTimeInstance(testVar);
  if (testTime == NULL) {
    CDBError("[FAILED] testTime is NULL");
    return 1;
  } else {
    CDBDebug("[OK] testTime is returned");
  }

  CTime::Date date;
  try {
    date = testTime->getDate(6600000000);
    CDBDebug("[OK] testTime->getDate(6600000000)");
  } catch (int e) {
    CDBError("[FAILED] testTime->getDate(6600000000)");
    return 1;
  }
  std::string dateString = testTime->dateToString(date);
  CDBDebug("dateString = [%s]", dateString.c_str());
  if (dateString == testDate) {
    CDBDebug("[OK] dateToString");
  } else {
    CDBError("[FAILED] dateToString expected [%s]: [%s]", testDate, dateString.c_str());
    return 1;
  }
  return 0;
}

int testCTime2Init(CDF::Variable *testVar, double valueToCheck) {
  CTime *adagucTime = CTime::GetCTimeInstance(testVar);

  try {
    double startGraphTime = adagucTime->dateToOffset(adagucTime->freeDateStringToDate("2014-08-08T11:22:33Z"));
    if (startGraphTime != valueToCheck) {
      CDBError("[FAILED] startGraphTime != %f, %f", valueToCheck, startGraphTime);
      return 1;
    } else {
      CDBDebug("[OK] startGraphTime == %f", valueToCheck);
    }
    adagucTime->getDate(0);
    CDBDebug("[OK] adagucTime->getDate(0) %f", startGraphTime);
  } catch (int e) {
    CDBError("[FAILED] testTime->getDate(0)");
    return 1;
  }
  return 0;
}

int testCTimeEpochTimeConversion() {
  bool failed = false;
  try {
    if (CTime::getEpochTimeFromDateString("Sun Sep 22 13:23:18 2019") != 1569158598) {
      CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"Sun Sep 22 13:23:18 2019\") != 1569158598");
      failed = true;
    } else {
      CDBDebug("[OK] CTime::getEpochTimeFromDateString(\"Sun Sep 22 13:23:18 2019\") == 1569158598");
    }
  } catch (int e) {
    failed = true;
    CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"Sun Sep 22 13:23:18 2019\") throws an exception");
  }

  try {
    if (CTime::getEpochTimeFromDateString("2019-09-22T13:23:18") != 1569158598) {
      CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18\") != 1569158598");
      failed = true;
    } else {
      CDBDebug("[OK] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18\") == 1569158598");
    }
  } catch (int e) {
    failed = true;
    CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18\") throws an exception");
  }

  try {
    if (CTime::getEpochTimeFromDateString("2019-09-22T13:23:18Z") != 1569158598) {
      CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18Z\") != 1569158598");
      failed = true;
    } else {
      CDBDebug("[OK] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18Z\") == 1569158598");
    }
  } catch (int e) {
    failed = true;
    CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"2019-09-22T13:23:18Z\") throws an exception");
  }

  try {
    CTime::getEpochTimeFromDateString("SHOULDTHROWEXCEPTION");
    failed = true;
    CDBError("[FAILED] CTime::getEpochTimeFromDateString(\"SHOULDTHROWEXCEPTION\") did not throw an exception");
  } catch (int e) {
    CDBDebug("[OK] CTime::getEpochTimeFromDateString(\"SHOULDTHROWEXCEPTION\") throws an exception");
  }

  try {
    CTime::Date date = CTime::periodToDate("P3Y4M5DT6H7M13S");
    if (CTime::dateToPeriod(date) != "P3Y4M5DT6H7M13S") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P3Y4M5DT6H7M13S\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"P3Y4M5DT6H7M13S\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P3Y4M5DT6H7M13S\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("P1234Y");
    if (CTime::dateToPeriod(date) != "P1234Y") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P1234Y\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"P1234Y\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P1234Y\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("P15M");
    if (CTime::dateToPeriod(date) != "P15M") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P15M\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"P15M\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P15M\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("P7D");
    if (CTime::dateToPeriod(date) != "P7D") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P7D\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"P7D\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"P7D\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("PT12H");
    if (CTime::dateToPeriod(date) != "PT12H") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT12H\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"PT12H\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT12H\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("PT1M");
    if (CTime::dateToPeriod(date) != "PT1M") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT1M\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"PT1M\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT1M\") throws an exception");
    failed = true;
  }

  try {
    CTime::Date date = CTime::periodToDate("PT30S");
    if (CTime::dateToPeriod(date) != "PT30S") {
      CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT30S\") is %s", CTime::dateToPeriod(date).c_str());
      failed = true;
    } else {
      CDBDebug("[OK] CTime::dateToPeriod(date).equals(\"PT30S\") is %s", CTime::dateToPeriod(date).c_str());
    }
  } catch (int e) {
    CDBError("[FAILED] CTime::dateToPeriod(date).equals(\"PT30S\") throws an exception");
    failed = true;
  }

  std::string f[] = {// 0                                                                                 //
                    "2019-09-22T13:23:18Z", "PT1H", "2019-09-22T12:23:18Z",
                    // 1                                                                                 //
                    "2019-09-22T13:23:18Z", "PT60M", "2019-09-22T12:23:18Z",
                    // 2                                                                                 //
                    "2019-09-22T13:23:18Z", "P1M", "2019-08-22T13:23:18Z",
                    // 3                                                                                 //
                    "2019-09-22T13:23:18Z", "P19Y08M21DT13H23M18S", "2000-01-01T00:00:00Z"};

  for (int j = 0; j < 4; j++) {
    std::string in = f[j * 3 + 0];
    std::string op = f[j * 3 + 1];
    std::string out = f[j * 3 + 2];
    try {
      CTime ctime;
      ctime.init("seconds since 1970-01-01", "none");
      CTime::Date date = ctime.ISOStringToDate(in);
      if (ctime.dateToISOString(ctime.subtractPeriodFromDate(date, op.c_str())) != out) {
        CDBError("[FAILED]!ctime.dateToISOString(ctime.subtractPeriodFromDate(date, \"%s\")) returns %s and not %s", op.c_str(),
                 ctime.dateToISOString(ctime.subtractPeriodFromDate(date, op.c_str())).c_str(), out.c_str());
        failed = true;
        break;
      } else {
        CDBDebug("[OK] CTime::subtractPeriodFromDate(\"%s\",(\"%s\" ) == (\"%s\")", in.c_str(), op.c_str(), out.c_str());
      }
    } catch (int e) {
      failed = true;
      CDBError("[FAILED]  CTime::subtractPeriodFromDate(\"%s\",(\"%s\" ) throws an exception", in.c_str(), op.c_str());
      break;
    }
  }

  return failed;
}

int testHDF5Reader() {
  CDBDebug("testHDF5Reader");
  std::string testFile = "./testdata/variable_string.h5";
  CDFReader *cdfReader = findReaderByFileName(testFile.c_str());
  CDFObject *cdfObject = new CDFObject();
  cdfObject->attachCDFReader(cdfReader);
  if (cdfReader->open(testFile.c_str()) != 0) {
    CDBError("[FAILED] testHDF5Reader was unable to open file %s", testFile.c_str());
    return 1;
  }
  std::string dumpString = CDF::dump(cdfObject);

  std::string expectedString = cdfObject->getVariableThrows("overview")->getAttributeThrows("product_datetime_start")->toString();

  if (expectedString != "22-NOV-2021;08:00:00.000") {
    CDBDebug("[FAILED] testHDF5Reader: expectedString 22-NOV-2021;08:00:00.000 is different then ");
    return 1;
  } else {
    CDBDebug("[OK] testHDF5Reader: expectedString is equal to dumpstring");
  }

  delete cdfObject;
  delete cdfReader;
  CTime::cleanInstances();

  return 0;
}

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
    CDBError("[FAILED] Zarr: unable to read %s from the NetCDF file", what.c_str());
    return false;
  }
  if (actual->readData(type, start, count, stride) != 0) {
    CDBError("[FAILED] Zarr: unable to read %s", what.c_str());
    return false;
  }
  if (!haveSameData(expected, actual)) {
    CDBError("[FAILED] Zarr: %s differs from the NetCDF file: %lu %s values, expected %lu %s values", what.c_str(), actual->getSize(), CDF::getCDFDataTypeName(actual->currentType).c_str(),
             expected->getSize(), CDF::getCDFDataTypeName(expected->currentType).c_str());
    if (actual->currentType != CDF_STRING && actual->getSize() > 0 && expected->getSize() > 0) {
      CDBError("first values: %f, expected %f", actual->getDataAt<double>(0), expected->getDataAt<double>(0));
    }
    return false;
  }
  return true;
}

static std::string attributesAsText(std::vector<CDF::Attribute *> &attributes) {
  std::vector<std::string> lines;
  for (auto attribute: attributes) lines.push_back(attribute->name + "=" + attribute->toString());
  std::sort(lines.begin(), lines.end());
  return CT::join(lines, ";");
}

/**
 * Reads the Zarr test stores (written by data/datasets/zarr/create_zarr_test_stores.py) and the NetCDF file with the same
 * data, and expects the same dimensions, variables, attributes and data, for the whole variables and for selections.
 */
static int compareZarrStoresWithNetCDF(const std::string &directory) {
  int failed = 0;
  for (const char *storeName: {"v2_consolidated.zarr", "v2_unconsolidated.zarr", "v3_consolidated.zarr", "v3_unconsolidated.zarr"}) {
    const std::string store = directory + storeName;
    // Opened for every store: the NetCDF reader keeps giving doubles for a variable that was once read as double
    CDFObject netcdf;
    CDFNetCDFReader netcdfReader;
    netcdf.attachCDFReader(&netcdfReader);
    if (netcdf.open((directory + "zarrtest.nc").c_str()) != 0) {
      CDBError("[FAILED] Zarr: unable to open the NetCDF file");
      return failed + 1;
    }
    if (!CDFZarrReader::isZarrLocation(store)) {
      CDBError("[FAILED] Zarr: %s is not recognized as a Zarr store", storeName);
      failed++;
    }
    CDFObject zarr;
    CDFZarrReader zarrReader;
    zarr.attachCDFReader(&zarrReader);
    if (zarr.open(store.c_str()) != 0) {
      CDBError("[FAILED] Zarr: unable to open %s", storeName);
      failed++;
      continue;
    }
    const int failuresBefore = failed;
    // The reader tells that it made the data model; the other global attributes are those of the NetCDF file
    CDF::Attribute *readerAttribute = zarr.getAttributeNE(ZARR_READER_ATTRIBUTE_NAME);
    if (readerAttribute == nullptr || readerAttribute->toString() != ZARR_READER_ATTRIBUTE_VALUE) {
      CDBError("[FAILED] Zarr: %s has no global attribute %s = %s", storeName, ZARR_READER_ATTRIBUTE_NAME, ZARR_READER_ATTRIBUTE_VALUE);
      failed++;
    }
    zarr.removeAttribute(ZARR_READER_ATTRIBUTE_NAME);
    if (attributesAsText(netcdf.attributes) != attributesAsText(zarr.attributes)) {
      CDBError("[FAILED] Zarr: global attributes of %s: [%s], expected [%s]", storeName, attributesAsText(zarr.attributes).c_str(), attributesAsText(netcdf.attributes).c_str());
      failed++;
    }
    if (netcdf.dimensions.size() != zarr.dimensions.size() || netcdf.variables.size() != zarr.variables.size()) {
      CDBError("[FAILED] Zarr: %s has %lu dimensions and %lu variables, expected %lu and %lu", storeName, zarr.dimensions.size(), zarr.variables.size(), netcdf.dimensions.size(),
               netcdf.variables.size());
      failed++;
    }
    for (auto dimension: netcdf.dimensions) {
      auto zarrDimension = zarr.getDimensionNE(dimension->name);
      if (zarrDimension == nullptr || zarrDimension->getSize() != dimension->getSize()) {
        CDBError("[FAILED] Zarr: dimension %s of %s is missing or has another length", dimension->name.c_str(), storeName);
        failed++;
      }
    }
    for (auto variable: netcdf.variables) {
      const std::string what = std::string(storeName) + ":" + variable->name;
      CDF::Variable *zarrVariable = zarr.getVariableNE(variable->name);
      if (zarrVariable == nullptr) {
        CDBError("[FAILED] Zarr: variable %s is missing", what.c_str());
        failed++;
        continue;
      }
      std::string dimensions, zarrDimensions;
      for (auto dimension: variable->dimensionlinks) dimensions += dimension->name + ",";
      for (auto dimension: zarrVariable->dimensionlinks) zarrDimensions += dimension->name + ",";
      if (variable->getNativeType() != zarrVariable->getNativeType() || dimensions != zarrDimensions || variable->isDimension != zarrVariable->isDimension) {
        CDBError("[FAILED] Zarr: %s is %s(%s), expected %s(%s)", what.c_str(), CDF::getCDFDataTypeName(zarrVariable->getNativeType()).c_str(), zarrDimensions.c_str(),
                 CDF::getCDFDataTypeName(variable->getNativeType()).c_str(), dimensions.c_str());
        failed++;
        continue;
      }
      if (attributesAsText(variable->attributes) != attributesAsText(zarrVariable->attributes)) {
        CDBError("[FAILED] Zarr: attributes of %s: [%s], expected [%s]", what.c_str(), attributesAsText(zarrVariable->attributes).c_str(), attributesAsText(variable->attributes).c_str());
        failed++;
      }

      // The whole variable in its own type
      const CDFType type = variable->getNativeType();
      if (!readAndCompare(variable, zarrVariable, type, nullptr, nullptr, nullptr, what)) failed++;

      // Selections: the same pattern on every dimension, and a different pattern per dimension
      const size_t numDims = variable->dimensionlinks.size();
      for (int pattern = 0; pattern < 10 && numDims > 0; pattern++) {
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
        if (!readAndCompare(variable, zarrVariable, type, start.data(), count.data(), stride.data(), what + selection)) failed++;
      }
      // The whole variable converted to another type
      if (type != CDF_STRING && !readAndCompare(variable, zarrVariable, CDF_DOUBLE, nullptr, nullptr, nullptr, what + " as double")) failed++;
      variable->freeData();
      zarrVariable->freeData();
    }
    if (failed == failuresBefore) {
      CDBDebug("[OK] Zarr: %s is the same as the NetCDF file", storeName);
    }
  }

  return failed;
}

int testZarrReader() {
  int failed = 0;
  // The test data is in the data directory of the repository, which the Docker build does not have
  const std::string directory = "../data/datasets/zarr/";
  if (access((directory + "zarrtest.nc").c_str(), R_OK) == 0) {
    failed += compareZarrStoresWithNetCDF(directory);
  } else {
    CDBDebug("[SKIPPED] Zarr: comparing the Zarr stores with the NetCDF file, %s is not there", directory.c_str());
  }

  // Locations
  const std::vector<std::pair<std::string, bool>> locations = {
      {"https://host:7443/bucket/store.zarr#mode=zarr,s3", true},
      {"https://host/bucket/store#mode=nczarr,s3&aws.region=eu-west-1", true},
      {"file:///data/store.zarr#mode=zarr,file", true},
      {"/data/store.zarr", true},
      {"/data/store.zarr/", true},
      {"s3://bucket/store.zarr", true},
      {"/data/store.zip#mode=zarr,zip", false},
      {"/data/file.nc", false},
      {"https://host/thredds/dodsC/file.nc", false},
  };
  for (const auto &location: locations) {
    if (CDFZarrReader::isZarrLocation(location.first) != location.second) {
      CDBError("[FAILED] Zarr: isZarrLocation(%s) should be %d", location.first.c_str(), location.second);
      failed++;
    }
  }

  // Opening a store that does not exist fails
  {
    CDFObject zarr;
    CDFZarrReader zarrReader;
    zarr.attachCDFReader(&zarrReader);
    if (zarr.open((directory + "does_not_exist.zarr").c_str()) == 0) {
      CDBError("[FAILED] Zarr: opening a store that does not exist succeeded");
      failed++;
    }
  }
  if (!failed) {
    CDBDebug("[OK] testZarrReader");
  }
  return failed > 0;
}

/* Compresses data as zlib (windowBits 15) or gzip (windowBits 15 + 16) */
static std::string deflateData(const std::string &data, int windowBits) {
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  if (deflateInit2(&stream, 1, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY) != Z_OK) return "";
  std::string compressed(deflateBound(&stream, data.size()) + 32, 0);
  stream.next_in = (Bytef *)data.data();
  stream.avail_in = (uInt)data.size();
  stream.next_out = (Bytef *)compressed.data();
  stream.avail_out = (uInt)compressed.size();
  const int result = deflate(&stream, Z_FINISH);
  compressed.resize(stream.total_out);
  deflateEnd(&stream);
  return result == Z_STREAM_END ? compressed : "";
}

/* zlib and gzip chunks are inflated whether the size of the chunk is known or not, and damaged chunks are refused */
int testZarrInflate() {
  int failed = 0;
  std::string data;
  for (size_t index = 0; index < 200000; index++) data += (char)((index * index / 7) % 251);
  const nlohmann::ordered_json noFilters;

  for (const char *id: {"zlib", "gzip"}) {
    const nlohmann::ordered_json compressor = {{"id", id}};
    const std::string compressed = deflateData(data, std::string(id) == "gzip" ? 15 + 16 : 15);
    if (compressed.empty()) {
      CDBError("[FAILED] Zarr inflate: unable to compress the test data as %s", id);
      return 1;
    }
    // The size of the chunk: not known, right, too small and too large. The chunk is decoded completely in all cases.
    for (const size_t expectedSize: {(size_t)0, data.size(), data.size() / 3, data.size() * 2}) {
      std::string chunk = compressed;
      const std::string error = Zarr::decodeChunk(compressor, noFilters, chunk, expectedSize);
      if (!error.empty() || chunk != data) {
        CDBError("[FAILED] Zarr inflate: %s with expected size %lu gave %lu bytes, error [%s]", id, expectedSize, chunk.size(), error.c_str());
        failed++;
      }
    }
    // A chunk that is cut off, and a chunk with damaged data, are refused
    for (const bool cutOff: {true, false}) {
      std::string chunk = compressed;
      if (cutOff) {
        chunk.resize(chunk.size() / 2);
      } else {
        for (size_t index = chunk.size() / 2; index < chunk.size() / 2 + 16; index++) chunk[index] = (char)~chunk[index];
      }
      if (Zarr::decodeChunk(compressor, noFilters, chunk, data.size()).empty() && chunk == data) {
        CDBError("[FAILED] Zarr inflate: a %s chunk that is %s was decoded as if it was complete", id, cutOff ? "cut off" : "damaged");
        failed++;
      }
    }
  }
  if (!failed) {
    CDBDebug("[OK] testZarrInflate");
  }
  return failed > 0;
}

/* Writes a file, making the directories of its path */
static bool writeFileWithDirectories(const std::string &path, const std::string &content) {
  for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1)) {
    if (mkdir(path.substr(0, slash).c_str(), 0700) != 0 && errno != EEXIST) return false;
  }
  FILE *file = fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool written = fwrite(content.data(), 1, content.size(), file) == content.size();
  return fclose(file) == 0 && written;
}

static void removeDirectory(const std::string &path) {
  DIR *directory = opendir(path.c_str());
  if (directory == nullptr) return;
  while (struct dirent *entry = readdir(directory)) {
    const std::string name = entry->d_name;
    if (name == "." || name == "..") continue;
    const std::string child = path + "/" + name;
    struct stat status;
    if (lstat(child.c_str(), &status) == 0 && S_ISDIR(status.st_mode)) {
      removeDirectory(child);
    } else {
      unlink(child.c_str());
    }
  }
  closedir(directory);
  rmdir(path.c_str());
}

/*
 * Zarr v3: the codecs that work on the bytes of a chunk, and a store with what the stores of testZarrReader do not have:
 * arrays that cannot be read, chunks that are not stored, a dimension without a name and an array without dimensions.
 */
int testZarrV3() {
  int failed = 0;
  auto check = [&failed](bool condition, const std::string &what) {
    if (!condition) {
      CDBError("[FAILED] Zarr v3: %s", what.c_str());
      failed++;
    }
  };

  // Codecs are given in the order of encoding. A crc32c checksum of 4 bytes follows what it was calculated over.
  std::string data;
  for (size_t index = 0; index < 50000; index++) data += (char)((index * index / 11) % 241);
  const nlohmann::ordered_json noConfiguration;
  const std::string checksum = "\1\2\3\4";
  struct Encoded {
    std::vector<std::string> codecs;
    std::string chunk;
  };
  const std::vector<Encoded> encodings = {
      {{"gzip"}, deflateData(data, 15 + 16)},
      {{"numcodecs.zlib"}, deflateData(data, 15)},
      {{"numcodecs.gzip", "crc32c"}, deflateData(data, 15 + 16) + checksum},
      {{"crc32c", "gzip"}, deflateData(data + checksum, 15 + 16)},
      {{"crc32c"}, data + checksum},
      {{}, data},
  };
  for (const auto &encoding: encodings) {
    std::vector<Zarr::DecodeStep> steps;
    std::string problem;
    for (const auto &codec: encoding.codecs) problem += Zarr::addDecodeStepV3(codec, noConfiguration, steps);
    // The size of the chunk is known or not known
    for (const size_t expectedSize: {data.size(), (size_t)0}) {
      std::string chunk = encoding.chunk;
      const std::string error = problem.empty() ? Zarr::decodeChunk(steps, chunk, expectedSize) : problem;
      check(error.empty() && chunk == data, "codecs [" + CT::join(encoding.codecs, ", ") + "] gave " + std::to_string(chunk.size()) + " bytes, error [" + error + "]");
    }
  }
  {
    std::vector<Zarr::DecodeStep> steps;
    check(!Zarr::addDecodeStepV3("lz4", noConfiguration, steps).empty() && steps.empty(), "a codec that is not supported should be refused");
    check(Zarr::addDecodeStepV3("crc32c", noConfiguration, steps).empty(), "crc32c should be supported");
    std::string tooShort = "abc";
    check(!Zarr::decodeChunk(steps, tooShort, 0).empty(), "a chunk that is too short for its checksum should be refused");
  }

  std::string directory = "/tmp/adaguc_testccdfdatamodel_zarrv3_XXXXXX";
  if (mkdtemp(directory.data()) == nullptr) {
    CDBError("[FAILED] unable to make a temporary directory %s", directory.c_str());
    return 1;
  }
  const std::string store = directory + "/store.zarr";
  auto arrayJson = [](const std::string &shape, const std::string &dataType, const std::string &fillValue, const std::string &codecs, const std::string &extra) {
    return "{\"zarr_format\": 3, \"node_type\": \"array\", \"shape\": " + shape + ", \"data_type\": " + dataType +
           ", \"chunk_grid\": {\"name\": \"regular\", \"configuration\": {\"chunk_shape\": " + shape + "}}, \"fill_value\": " + fillValue + ", \"codecs\": " + codecs + extra + "}";
  };
  const std::string bytesCodec = "[{\"name\": \"bytes\", \"configuration\": {\"endian\": \"little\"}}]";
  const int32_t seven = 7;
  bool written = writeFileWithDirectories(store + "/zarr.json", "{\"zarr_format\": 3, \"node_type\": \"group\", \"attributes\": {\"title\": \"a store\"}}");
  // Chunks that are not stored hold the fill value, which does not become a _FillValue attribute; the second dimension has no name
  written &= writeFileWithDirectories(store + "/missing/zarr.json", arrayJson("[2, 3]", "\"int16\"", "-5", bytesCodec, ", \"dimension_names\": [\"y\", null], \"attributes\": {\"units\": \"m\"}"));
  // The fill value as the bits of a float: a NaN
  written &= writeFileWithDirectories(store + "/bits/zarr.json", arrayJson("[2]", "\"float32\"", "\"0x7fc00000\"", bytesCodec, ""));
  // An array without dimensions has one chunk, named c. Codecs without configuration can be given by their name only.
  written &= writeFileWithDirectories(store + "/group/scalar/zarr.json", arrayJson("[]", "\"int32\"", "0", "[\"bytes\"]", ""));
  written &= writeFileWithDirectories(store + "/group/scalar/c", std::string((const char *)&seven, sizeof(seven)));
  written &= writeFileWithDirectories(store + "/group/zarr.json", "{\"zarr_format\": 3, \"node_type\": \"group\"}");
  // Arrays that cannot be read are variables that give an error when read; a data type that is not supported is skipped
  written &= writeFileWithDirectories(
      store + "/sharded/zarr.json", arrayJson("[4, 4]", "\"float32\"", "0.0", "[{\"name\": \"sharding_indexed\", \"configuration\": {\"chunk_shape\": [2, 2], \"codecs\": " + bytesCodec + "}}]", ""));
  written &= writeFileWithDirectories(store + "/lz4/zarr.json", arrayJson("[4]", "\"float32\"", "0.0", "[\"bytes\", {\"name\": \"lz4\"}]", ""));
  written &= writeFileWithDirectories(store + "/half/zarr.json", arrayJson("[4]", "\"float16\"", "0.0", bytesCodec, ""));
  check(written, "unable to write the test store " + store);

  if (written) {
    CDFObject zarr;
    CDFZarrReader zarrReader;
    zarr.attachCDFReader(&zarrReader);
    check(zarr.open(store.c_str()) == 0, "unable to open the test store");
    CDF::Attribute *title = zarr.getAttributeNE("title");
    check(title != nullptr && title->toString() == "a store", "the attributes of the root group should be the global attributes");

    CDF::Variable *missing = zarr.getVariableNE("missing");
    check(missing != nullptr && missing->dimensionlinks.size() == 2 && missing->dimensionlinks[0]->name == "y" && missing->dimensionlinks[1]->name == "_Anonymous_Dim_3",
          "missing should have the dimensions y and _Anonymous_Dim_3");
    if (missing != nullptr) {
      check(missing->getAttributeNE("_FillValue") == nullptr && attributesAsText(missing->attributes) == "units=m", "the fill value of an array should not become its _FillValue");
      check(missing->readData(CDF_SHORT) == 0 && missing->getSize() == 6 && missing->getDataAt<short>(0) == -5 && missing->getDataAt<short>(5) == -5,
            "chunks that are not stored should hold the fill value");
    }
    CDF::Variable *bits = zarr.getVariableNE("bits");
    check(bits != nullptr && bits->readData(CDF_FLOAT) == 0 && bits->getSize() == 2 && std::isnan(bits->getDataAt<float>(1)), "the fill value 0x7fc00000 should be a NaN");
    CDF::Variable *scalar = zarr.getVariableNE("group/scalar");
    check(scalar != nullptr && scalar->dimensionlinks.empty() && scalar->readData(CDF_INT) == 0 && scalar->getSize() == 1 && scalar->getDataAt<int>(0) == 7, "group/scalar should have the value 7");

    for (const char *name: {"sharded", "lz4"}) {
      CDF::Variable *variable = zarr.getVariableNE(name);
      check(variable != nullptr, std::string(name) + " should be a variable");
      if (variable != nullptr) check(variable->readData(CDF_FLOAT) != 0, std::string("reading ") + name + " should fail");
    }
    check(zarr.getVariableNE("half") == nullptr, "an array of a data type that is not supported should be skipped");
  }
  removeDirectory(directory);

  if (!failed) {
    CDBDebug("[OK] testZarrV3");
  }
  return failed > 0;
}

int main(int, char **) {
  bool failed = false;
  CDBDebug("Testing CTime");
  CDF::Variable *testVarA = new CDF::Variable();
  testVarA->setAttributeText("units", "seconds since 1904-01-01 00:00:00.000 00:00");
  CDF::Variable *testVarB = new CDF::Variable();
  testVarB->setAttributeText("units", "seconds since 2004-01-01 00:00:00.000 00:00");

  if (testCTimeInit(testVarA, "21130221T212000") != 0) failed = true;
  if (testCTime2Init(testVarA, 3490341753.000000) != 0) failed = true;
  if (testCTimeInit(testVarB, "22130222T212000") != 0) failed = true;
  if (testCTime2Init(testVarB, 0334581753.000000) != 0) failed = true;
  if (testCTimeInit(testVarA, "21130221T212000") != 0) failed = true;
  if (testCTimeInit(testVarB, "22130222T212000") != 0) failed = true;

  if (testCTimeEpochTimeConversion() != 0) failed = true;

  if (testHDF5Reader() != 0) failed = true;

  if (testZarrReader() != 0) failed = true;

  if (testZarrInflate() != 0) failed = true;

  if (testZarrV3() != 0) failed = true;

  CTime::cleanInstances();
  delete testVarA;
  delete testVarB;
  if (failed) {
    CDBError("[FAILED] Some tests failed.");
  }
  return failed;
}
