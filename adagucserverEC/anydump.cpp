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

#include <cstdio>
#include <cstdlib>
#include <vector>
#include "CDebugger.h"
#include "CCDFDataModel.h"
#include <utils.h>
#include "kerchunk/KerchunkWriter.h"

/**
 * Writes the kerchunk references of a NetCDF file on disk, over HTTP(S) or on S3, to the output file or else to the standard output.
 *
 * @return 0 on success, otherwise 1 with the error logged
 */
static int writeKerchunkReferences(const std::string &netcdfFile, const Kerchunk::WriterOptions &options, const std::string &outputFile) {
  // The standard output is for the references: what is logged, like where the credentials for S3 come from, goes to the standard error
  setDebugFunction(_printErrorStream);
  std::string problem, references;
  if (!outputFile.empty()) {
    problem = Kerchunk::writeReferenceFile(netcdfFile, options, outputFile);
  } else {
    problem = Kerchunk::createReferences(netcdfFile, options, references);
    if (problem.empty() && (fwrite(references.data(), 1, references.size(), stdout) != references.size() || fflush(stdout) != 0)) problem = "unable to write to the standard output";
  }
  if (!problem.empty()) {
    CDBError("%s", problem.c_str());
    return 1;
  }
  return 0;
}

int main(int argCount, char **argVars) {
  CDFReader *cdfReader = NULL;
  CDFObject *cdfObject = NULL;
  if (argCount <= 2) {
    printf("anydump [-h] [-json] [-v <variable name>] [-ncml <ncml file>] file\n");
    printf("anydump -kerchunk [-location <location>] [-inline <bytes>] [-o <reference file>] file\n");
    printf("File can be any of the ADAGUC supported files, like NetCDF, HDF5, PNG, GeoJSON, CSV, kerchunk references\n");
    printf("  [-h]                  Header information in ncdump format.\n");
    printf("  [-json]               Header information in ADAGUC json format\n");
    printf("  [-v <variable name>]  Dump specific variable\n");
    printf("  [-ncml <ncml file>]   Dump with ncml file\n");
    printf("  [-kerchunk]           Write kerchunk references for a NetCDF3 or NetCDF4 file, see doc/info/kerchunk.md. The file is a\n");
    printf("                        path, https://host/path/file.nc, s3://bucket/key or https://host/bucket/key#mode=s3: of a file\n");
    printf("                        that is not on disk, only the headers are read\n");
    printf("  [-location <location>] With -kerchunk: where the NetCDF file will be read from, like https://host/bucket/file.nc.\n");
    printf("                        A relative path is relative to the reference file. Default: where the file is now\n");
    printf("  [-inline <bytes>]     With -kerchunk: variables stored in less bytes go in the references themselves. Default: 20000\n");
    printf("  [-o <reference file>] With -kerchunk: write to this file. Default: to the standard output\n");
    return 0;
  }

  std::string variableName, ncmlFile, kerchunkOutputFile;
  bool dumpHeader = false;
  bool dumpAsJSON = false;
  bool writeKerchunk = false;
  Kerchunk::WriterOptions kerchunkOptions;

  for (int j = 0; j < argCount; j++) {
    std::string cmdType = argVars[j];
    if (cmdType == "-h") dumpHeader = true;
    if (cmdType == "-json") dumpAsJSON = true;
    if (cmdType == "-v") {
      if (j + 1 >= argCount) {
        CDBError("Not enough arguments, please specify the variable");
        return 1;
      }
      variableName = argVars[j + 1];
    }
    if (cmdType == "-ncml") {
      if (j + 1 >= argCount) {
        CDBError("Not enough arguments, please specify the ncml file");
        return 1;
      }
      ncmlFile = argVars[j + 1];
    }
    if (cmdType == "-kerchunk") writeKerchunk = true;
    if (cmdType == "-location" || cmdType == "-inline" || cmdType == "-o") {
      // The last argument is the file
      if (j + 2 >= argCount) {
        CDBError("Not enough arguments, please specify the value of %s", cmdType.c_str());
        return 1;
      }
      const std::string value = argVars[j + 1];
      if (cmdType == "-location") kerchunkOptions.location = value;
      if (cmdType == "-o") kerchunkOutputFile = value;
      if (cmdType == "-inline") {
        char *end = nullptr;
        kerchunkOptions.inlineThreshold = strtoull(value.c_str(), &end, 10);
        if (value.empty() || *end != '\0' || value[0] == '-') {
          CDBError("The value of -inline [%s] is not a number of bytes", value.c_str());
          return 1;
        }
      }
      j++;
    }
  }

  std::string inputFile = argVars[argCount - 1]; //"/nobackup/users/plieger/projects/msgcpp/oud/meteosat9.fl.geo.h5";

  if (writeKerchunk) return writeKerchunkReferences(inputFile, kerchunkOptions, kerchunkOutputFile);

  int status = 0;
  try {
    cdfObject = new CDFObject();
    cdfReader = findReaderByFileName(inputFile);

    if (cdfReader == NULL) {
      CDBError("Unrecognized extension");
      throw __LINE__;
    }
    cdfObject->attachCDFReader(cdfReader);
    status = cdfReader->open(inputFile.c_str());
    if (status != 0) {
      CDBError("Unable to read file %s", inputFile.c_str());
      throw(__LINE__);
    }

    if (!ncmlFile.empty()) {
      CDBDebug("Applying NCML [%s]", ncmlFile.c_str());
      cdfObject->applyNCMLFile(ncmlFile.c_str());
    }

    if (dumpHeader && !dumpAsJSON) {
      std::string dumpString = CDF::dump(cdfObject);
      printf("%s\n", dumpString.c_str());
    }
    if (dumpAsJSON) {
      std::string dumpString = CDF::dumpAsJSON(cdfObject);
      printf("%s\n", dumpString.c_str());
    }

    if (!variableName.empty()) {
      CDF::Variable *var = cdfObject->getVariableNE(variableName.c_str());
      if (var == NULL) {
        CDBError("Variable not found");
        throw(__LINE__);
      }

      printf("// Data dump for variable [%s]:\n", var->name.c_str());
      std::string dumpString = CDF::dump(var);
      printf("%s\n", dumpString.c_str());

      bool isString = var->getNativeType() == CDF_STRING;

      if (!isString) {
        var->readData(var->getNativeType());
        printf("[");
        for (size_t j = 0; j < var->getSize(); j++) {
          if (var->dimensionlinks.size() > 0) {
            size_t firstDimSize = var->dimensionlinks[var->dimensionlinks.size() - 1]->getSize();
            if (j % firstDimSize == 0 && j != 0) {
              printf("]\n[");
            }
          }
          if (var->getNativeType() == CDF_CHAR) {
            printf("%c", ((char *)var->data)[j]);
          }
          if (var->getNativeType() == CDF_SHORT || var->getNativeType() == CDF_USHORT) {
            printf("%d", ((short *)var->data)[j]);
          }
          if (var->getNativeType() == CDF_INT || var->getNativeType() == CDF_UINT) {
            printf("%d", ((int *)var->data)[j]);
          }
          if (var->getNativeType() == CDF_INT64 || var->getNativeType() == CDF_UINT64) {
            printf("%ld", ((long *)var->data)[j]);
          } else if (var->getNativeType() == CDF_FLOAT) {
            printf("%g, ", ((float *)var->data)[j]);
          } else if (var->getNativeType() == CDF_DOUBLE) {
            printf("%g, ", ((double *)var->data)[j]);
          }
        }
        printf("]\n");
      } else {

        var->readData(CDF_STRING);
        printf("[");

        for (size_t j = 0; j < var->getSize(); j++) {
          if (var->dimensionlinks.size() > 0) {
            size_t firstDimSize = var->dimensionlinks[var->dimensionlinks.size() - 1]->getSize();
            if (j % firstDimSize == 0 && j != 0) {
              printf("]\n[");
            }
          }
          printf("\"%s\",\n ", ((char **)var->data)[j]);
        }
        printf("]\n");
      }
    }

    delete cdfReader;
    cdfReader = NULL;
    delete cdfObject;
    cdfObject = NULL;
  } catch (int e) {
    delete cdfReader;
    cdfReader = NULL;
    delete cdfObject;
    cdfObject = NULL;
  }

  CTime::cleanInstances();
  return 0;
}
