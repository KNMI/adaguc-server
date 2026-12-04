/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Generic Data model to read netcdf and hdf5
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

#include "CCDFHDF5IO.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstring>
#include "CDFCopyData.h"

#define CCDFHDF5IO_GROUPSEPARATOR "."

static const bool CCDFHDF5IO_DEBUG = false;

int CDFHDF5Reader::CustomForecastReader::readData(CDF::Variable *thisVar, size_t *start, size_t *count, ptrdiff_t *stride) {
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("READ data for %s called", thisVar->name.c_str());
  }

  std::vector<size_t> newstart(thisVar->dimensionlinks.size());
  for (size_t j = 0; j < thisVar->dimensionlinks.size(); j++) {
    newstart[j] = start[j];
    if (CCDFHDF5IO_DEBUG) {
      CDBDebug("%s %zu %zu %zu %td", thisVar->dimensionlinks[j]->name.c_str(), j, start[j], count[j], stride[j]);
    }
  }
  newstart[0] = 0;
  std::string varName = CT::printf("image%d%simage_data", (int)start[0] + 1, CCDFHDF5IO_GROUPSEPARATOR);
  CDF::Variable *var = ((CDFObject *)thisVar->getParentCDFObject())->getVariableThrows(varName.c_str());

  CDBDebug("Start reading %s", var->name.c_str());

  CDFType readType = thisVar->getType();
  int status = var->readData(readType, newstart.data(), count, stride, true);

  if (status != 0) {
    CDBError("CustomForecastReader: Unable to read variable %s", thisVar->name.c_str());
    return 1;
  }

  CDF::freeData(&thisVar->data);
  int size = 1;
  for (size_t j = 0; j < thisVar->dimensionlinks.size(); j++) {
    size *= int((float(count[j]) / float(stride[j])) + 0.5);
  }
  thisVar->setSize(size);
  CDF::allocateData(thisVar->getType(), &thisVar->data, size);
  status = CDFCopyData(thisVar->data, thisVar->getType(), var->data, thisVar->getType(), 0, 0, size);
  if (status != 0) {
    CDBError("Unable to copy data");
    throw("__LINE__");
  }

  return 0;
}

CDFHDF5Reader::CDFHDF5Reader() : CDFReader() {
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("CCDFHDF5IO init");
  }
  H5F_file = -1;
  // Get error strack
  error_stack = H5Eget_current_stack();
  /* Save old error handler */
  /* Turn off error handling */
  H5Eset_auto2(error_stack, NULL, NULL);
  H5Eset_auto2(H5E_DEFAULT, NULL, NULL);
  b_EnableKNMIHDF5toCFConversion = false;
  b_EnableODIMHDF5toCFConversion = false;
  b_KNMIHDF5UseEndTime = false;
  forecastReader = NULL;
  fileIsOpen = false;
}

int CDFHDF5Reader::readDimensions() { return 0; }
int CDFHDF5Reader::readAttributes(std::vector<CDF::Attribute *> &, int, int) { return 0; }
int CDFHDF5Reader::readVariables() { return 0; }

CDFHDF5Reader::~CDFHDF5Reader() {
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("CCDFHDF5IO close");
  }
  close();
  /* Restore previous error handler */
}

CDFType CDFHDF5Reader::typeConversion(hid_t type) {
  if (H5Tequal(type, H5T_NATIVE_SCHAR) > 0) return CDF_BYTE;
  if (H5Tequal(type, H5T_NATIVE_UCHAR) > 0) return CDF_UBYTE;
  if (H5Tequal(type, H5T_NATIVE_CHAR) > 0) return CDF_CHAR;
  if (H5Tequal(type, H5T_NATIVE_SHORT) > 0) return CDF_SHORT;
  if (H5Tequal(type, H5T_NATIVE_USHORT) > 0) return CDF_USHORT;
  if (H5Tequal(type, H5T_NATIVE_INT) > 0) return CDF_INT;
  if (H5Tequal(type, H5T_NATIVE_UINT) > 0) return CDF_UINT;
  if (H5Tequal(type, H5T_NATIVE_FLOAT) > 0) return CDF_FLOAT;
  if (H5Tequal(type, H5T_NATIVE_DOUBLE) > 0) return CDF_DOUBLE;

  if (H5Tequal(type, H5T_NATIVE_LONG) > 0) return CDF_INT;
  if (H5Tequal(type, H5T_NATIVE_ULONG) > 0) return CDF_UINT;

  if (H5Tequal(type, H5T_NATIVE_LLONG) > 0) {
    CDBWarning("Warning: HDF5 type H5T_NATIVE_LLONG is not supported");
  }
  if (H5Tequal(type, H5T_NATIVE_ULLONG) > 0) {
    CDBWarning("Warning: HDF5 type H5T_NATIVE_ULLONG is not supported");
  }

  return CDF_NONE;
}

hid_t CDFHDF5Reader::cdfTypeToHDFType(CDFType type) {
  switch (type) {
  case CDF_BYTE:
    return H5T_NATIVE_SCHAR;
    break;
  case CDF_UBYTE:
    return H5T_NATIVE_UCHAR;
    break;
  case CDF_CHAR:
    return H5T_NATIVE_CHAR;
    break;
  case CDF_SHORT:
    return H5T_NATIVE_SHORT;
    break;
  case CDF_USHORT:
    return H5T_NATIVE_USHORT;
    break;
  case CDF_INT:
    return H5T_NATIVE_INT;
    break;
  case CDF_UINT:
    return H5T_NATIVE_UINT;
    break;
  case CDF_FLOAT:
    return H5T_NATIVE_FLOAT;
    break;
  case CDF_DOUBLE:
    return H5T_NATIVE_DOUBLE;
    break;
  }

  CDBWarning("Warning: unknown CDFType type (%d)", type);
  return H5T_NATIVE_DOUBLE;
}

CDF::Dimension *CDFHDF5Reader::makeDimension(const std::string &name, size_t len) {
  CDF::Dimension *dim = NULL;
  for (size_t j = 0; j < cdfObject->dimensions.size(); j++) {
    if (cdfObject->dimensions[j]->length == len) {
      if (name[4] == cdfObject->dimensions[j]->name.c_str()[4]) {
        dim = cdfObject->dimensions[j];
        return dim;
      }
    }
  }
  std::string dimName = CT::printf("%s_%d", name.c_str(), int(cdfObject->dimensions.size()));
  dim = new CDF::Dimension();
  dim->length = len;
  CDF::Variable *var = new CDF::Variable();
  var->setCDFReaderPointer(this);
  var->setParentCDFObject(cdfObject);
  var->setName(dimName);
  var->id = cdfObject->variables.size();
  var->isDimension = true;
  var->dimensionlinks.push_back(dim);
  var->currentType = CDF_DOUBLE;
  var->nativeType = CDF_DOUBLE;
  if (CDF::allocateData(var->currentType, &var->data, dim->length)) {
    throw(__LINE__);
  }
  for (size_t i = 0; i < dim->length; i++) ((float *)var->data)[i] = 0.0f;
  var->setSize(dim->length);
  cdfObject->variables.push_back(var);
  cdfObject->dimensions.push_back(dim);
  dim->setName(dimName);

  return dim;
}

void CDFHDF5Reader::list(hid_t groupID, const std::string &groupName) {
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("list '%s'", groupName.c_str());
  }

  H5G_info_t group_info;
  H5Gget_info(groupID, &group_info);
  char name[256];

  for (int j = 0; j < (int)group_info.nlinks; j++) {
    H5Lget_name_by_idx(groupID, ".", H5_INDEX_NAME, H5_ITER_INC, j, name, 255, H5P_DEFAULT);
    if (CCDFHDF5IO_DEBUG) {
      CDBDebug("Getting group '%s'", name);
    }

    hid_t objectID = H5Oopen(groupID, name, H5P_DEFAULT);
    H5I_type_t type = H5Iget_type(objectID);

    if (type == H5I_GROUP) {

      hid_t newGroupID = H5Gopen2(groupID, name, H5P_DEFAULT);

      if (newGroupID > 0) {
        std::string temp = groupName.empty() ? std::string(name) : CT::printf("%s%s%s", groupName.c_str(), CCDFHDF5IO_GROUPSEPARATOR, name);

        CDF::Variable *var = new CDF::Variable();
        var->currentType = CDF_CHAR;
        var->nativeType = CDF_CHAR;
        var->isDimension = false;
        var->setName(temp);
        var->id = cdfObject->variables.size();
        var->setCDFReaderPointer(this); // TODO
        var->setParentCDFObject(cdfObject);
        // Attributes:
        readAttributes(var->attributes, newGroupID);
        cdfObject->variables.push_back(var);
        list(newGroupID, temp);
        H5Gclose(newGroupID);
      }
    }

    if (type == H5I_DATASET) {
      if (CCDFHDF5IO_DEBUG) {
        CDBDebug("H5I_DATASET: %" PRId64 ",%s", groupID, name);
      }
      hid_t datasetID = H5Dopen2(groupID, name, H5P_DEFAULT);
      if (CCDFHDF5IO_DEBUG) {
        CDBDebug("Opened dataset %s with id %" PRId64 " from %" PRId64, name, datasetID, groupID);
      }
      if (datasetID > 0) {
        hid_t datasetType = H5Dget_type(datasetID);
        if (datasetType > 0) {
          hid_t datasetNativeType = H5Tget_native_type(datasetType, H5T_DIR_ASCEND);
          if (datasetNativeType > 0) {
            std::string varName = groupName.empty() ? std::string(name) : CT::printf("%s%s%s", groupName.c_str(), CCDFHDF5IO_GROUPSEPARATOR, name);

            int cdfType = typeConversion(datasetNativeType);
            if (cdfType != CDF_NONE) {
              if (CCDFHDF5IO_DEBUG) {
                CDBDebug("DataType is %s", CDF::getCDFDataTypeName(cdfType).c_str());
              }

              hid_t HDF5_dataspace = H5Dget_space(datasetID); /* dataspace handle */
              int ndims = H5Sget_simple_extent_ndims(HDF5_dataspace);
              if (ndims > 19) {
                CDBError("Maximum number of 20 dimensions supported, got %d dimensions", ndims);
                return;
              }
              hsize_t dims_out[20];
              H5Sget_simple_extent_dims(HDF5_dataspace, dims_out, NULL);
              CDF::Variable *var = cdfObject->getVariableNE(varName);
              if (var == NULL) {
                var = new CDF::Variable();
                cdfObject->variables.push_back(var);
              }
              var->currentType = cdfType;
              var->nativeType = cdfType;
              var->isDimension = false;
              var->setName(varName);

              if (CCDFHDF5IO_DEBUG) {
                CDBDebug("Adding %s", varName.c_str());
              }
              var->id = cdfObject->variables.size();
              var->setCDFReaderPointer(this);
              var->setParentCDFObject(cdfObject);
              readAttributes(var->attributes, datasetID);
              if (CCDFHDF5IO_DEBUG) {
                CDBDebug("%s%s%s", groupName.c_str(), CCDFHDF5IO_GROUPSEPARATOR, name);
              }
              CDF::Dimension *dim;

              for (int d = 0; d < ndims; d++) {
                if (CCDFHDF5IO_DEBUG) {
                  CDBDebug("Dim size %d=%zu\t", d, (size_t)dims_out[d]);
                }
                // Make fake dimensions
                std::string dimname = CT::printf("dim_%d", d);
                if (ndims == 2) {
                  if (d == 0) dimname[4] = 'y';
                  if (d == 1) dimname[4] = 'x';
                }
                if (CCDFHDF5IO_DEBUG) {
                  CDBDebug("Making dimension %s", dimname.c_str());
                }
                dim = makeDimension(dimname, dims_out[d]);
                var->dimensionlinks.push_back(dim);
              }

              H5Sclose(HDF5_dataspace);
              H5Tclose(datasetNativeType);
            } else {
            }
          }
        }

        H5Dclose(datasetID);
      }
    }
    H5Oclose(objectID);
  }
}

int CDFHDF5Reader::open(const char *fileName) {
  std::string cpy = (fileName);
  this->fileName = cpy.c_str();
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Opening HDF5 file %s", this->fileName.c_str());
  }
  H5F_file = H5Fopen(this->fileName.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT);

  if (H5F_file < 0) {
    CDBError("could not open HDF5 file [%s]", this->fileName.c_str());
    return 1;
  }

  // Read global attributes
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Opening group \"%s\"", CCDFHDF5IO_GROUPSEPARATOR);
  }
  hid_t HDF5_group = H5Gopen2(H5F_file, ".", H5P_DEFAULT);
  if (HDF5_group < 0) {
    CDBError("could not open HDF5 group");
    H5Fclose(H5F_file);

    return 1;
  }
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("readAttributes");
  }
  readAttributes(cdfObject->attributes, HDF5_group); // TODO
  H5Gclose(HDF5_group);

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("list");
  }
  list(H5F_file, "");
  // Set before the conversions: a conversion that reads data (like the KNMI LGT conversion) must not open and list the file again
  fileIsOpen = true;

  if (b_EnableKNMIHDF5toCFConversion) {
    if (CCDFHDF5IO_DEBUG) {
      CDBDebug("convertKNMIHDF5toCF()");
    }
    int status = convertKNMIHDF5toCF();
    if (status == 1) return 1;
    status = convertNWCSAFtoCF();
    if (status == 1) return 1;
    status = convertLSASAFtoCF();
    if (status == 1) return 1;
  }
  if (b_EnableODIMHDF5toCFConversion) {
    int status = convertODIMHDF5toCF();
    if (status == 1) return 1;
  }
  return 0;
}
int CDFHDF5Reader::close() {
  if (H5F_file != -1) H5Fclose(H5F_file);
  if (forecastReader != NULL) {
    delete forecastReader;
    forecastReader = NULL;
  }
  fileIsOpen = false;
  return 0;
}

hid_t CDFHDF5Reader::openH5GroupByName(std::string &varNameOut, const std::string &variableGroupName) {
  if (fileIsOpen == false) {
    if (open(fileName.c_str()) != 0) return -1;
  }
  hid_t HDF5_group = H5F_file;
  hid_t newGroupID;
  auto paths = CT::split(variableGroupName, CCDFHDF5IO_GROUPSEPARATOR);
  if (paths.size() == 0) {
    return -1;
  }
  for (size_t j = 0; j < paths.size() - 1; j++) {

    newGroupID = H5Gopen2(HDF5_group, paths[j].c_str(), H5P_DEFAULT);
    if (newGroupID < 0) {
      CDBError("group %s for variable %s not found", paths[j].c_str(), variableGroupName.c_str());
      return -1;
    }

    opengroups.push_back(newGroupID);
    HDF5_group = newGroupID;
  }

  varNameOut = paths[paths.size() - 1];
  return HDF5_group;
}
void CDFHDF5Reader::closeH5GroupByName(const char *variableGroupName) {
  ignoreParameter(variableGroupName);
  while (opengroups.size() > 0) {
    if (CCDFHDF5IO_DEBUG) {
      CDBDebug("closing with id %" PRId64, opengroups.back());
    }
    opengroups.pop_back();
  }
}
int CDFHDF5Reader::_readVariableData(CDF::Variable *var, CDFType type, size_t *start, size_t *count, ptrdiff_t *) {
  if (var->data != NULL) {
    CDBWarning("Not reading any data because it is already in memory");
    return 0;
  }
  if (fileIsOpen == false) {
    CDBError("openH5GroupByName: File is not open");
    CDBDebug("Trying to open [%s]", fileName.c_str());
    if (open(fileName.c_str()) != 0) return -1;
  }

  for (auto *dim: var->dimensionlinks) {
    // Nothing to read when a dimension has length zero, like the discharges of a KNMI LGT file without discharges
    if (dim->getSize() == 0) {
      var->setSize(0);
      var->setType(type);
      return 0;
    }
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Reading %s --> %s with type %s", var->name.c_str(), var->orgName.c_str(), CDF::getCDFDataTypeName(type).c_str());
  }
  std::string varName;
  hid_t HDF5_group = openH5GroupByName(varName, var->orgName);
  if (HDF5_group > 0) {
    if (CCDFHDF5IO_DEBUG) {
      CDBDebug("Group  %s Openend, got variable %s", var->orgName.c_str(), varName.c_str());
    }
    hid_t datasetID = H5Dopen2(HDF5_group, varName.c_str(), H5P_DEFAULT);
    if (datasetID > 0) {
      if (CCDFHDF5IO_DEBUG) {
        CDBDebug("Dataset Openend");
      }
      hid_t HDF5_dataspace = H5Dget_space(datasetID);
      int ndims = H5Sget_simple_extent_ndims(HDF5_dataspace);

      std::vector<hsize_t> dims_out(ndims);
      std::vector<hsize_t> mem_count(ndims);
      std::vector<hsize_t> mem_start(ndims);
      std::vector<hsize_t> data_count(ndims);
      std::vector<hsize_t> data_start(ndims);

      H5Sget_simple_extent_dims(HDF5_dataspace, dims_out.data(), NULL);

      int totalVariableSize = 1;
      int dimDiff = var->dimensionlinks.size() - ndims;
      if (dimDiff < 0) dimDiff = 0;
      for (int d = 0; d < ndims; d++) {
        mem_start[d] = 0;
        mem_count[d] = count[d + dimDiff];
        data_start[d] = start[d + dimDiff]; // mem_start[d];
        data_count[d] = mem_count[d];
        if (CCDFHDF5IO_DEBUG) {
          CDBDebug("%d %llu, %llu", d, static_cast<unsigned long long>(data_start[d]), static_cast<unsigned long long>(data_count[d]));
        }
        totalVariableSize *= mem_count[d];
        ;
      }

      if (CCDFHDF5IO_DEBUG) {
        CDBDebug("totalVariableSize= %d", totalVariableSize);
      }
      var->setSize(totalVariableSize);
      if (CDF::allocateData(type, &var->data, var->getSize())) {
        throw(__LINE__);
      }
      var->setType(type);
      hid_t HDF5_memspace = H5Screate_simple(ndims, mem_count.data(), NULL);
      H5Sselect_hyperslab(HDF5_memspace, H5S_SELECT_SET, mem_start.data(), NULL, mem_count.data(), NULL);
      H5Sselect_hyperslab(HDF5_dataspace, H5S_SELECT_SET, data_start.data(), NULL, data_count.data(), NULL);
      hid_t datasetType = cdfTypeToHDFType(type);
      H5Dread(datasetID, datasetType, HDF5_memspace, HDF5_dataspace, H5P_DEFAULT, var->data);

      H5Sclose(HDF5_memspace);
      H5Sclose(HDF5_dataspace);
      H5Dclose(datasetID);
    } else {
      CDBError("Unable to open variable %s with group ID %d", varName.c_str(), (int)HDF5_group);
      closeH5GroupByName(var->name.c_str());
      return 1;
    }
  } else {
    closeH5GroupByName(var->name.c_str());
    CDBError("Unable to open HDF5 group name %s", var->orgName.c_str());
    return 1;
  }
  closeH5GroupByName(var->name.c_str());
  return 0;
}
int CDFHDF5Reader::_readVariableData(CDF::Variable *var, CDFType type) {
  // All ready in memory
  int status = 0;
  if (var->data != NULL) {
    return 0;
  }

  for (auto *dim: var->dimensionlinks) {
    // Nothing to read when a dimension has length zero, like the discharges of a KNMI LGT file without discharges
    if (dim->getSize() == 0) {
      var->setSize(0);
      var->setType(type);
      return 0;
    }
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Reading %s == %s with type %s", var->name.c_str(), var->orgName.c_str(), CDF::getCDFDataTypeName(type).c_str());
  }

  std::string varName;
  hid_t HDF5_group = openH5GroupByName(varName, var->orgName);
  if (HDF5_group > 0) {
    hid_t datasetID = H5Dopen2(HDF5_group, varName.c_str(), H5P_DEFAULT);
    if (datasetID > 0) {
      hid_t HDF5_dataspace = H5Dget_space(datasetID);
      int ndims = H5Sget_simple_extent_ndims(HDF5_dataspace);

      std::vector<hsize_t> dims_out(ndims);
      std::vector<hsize_t> mem_count(ndims);
      std::vector<hsize_t> mem_start(ndims);
      H5Sget_simple_extent_dims(HDF5_dataspace, dims_out.data(), NULL);

      int totalVariableSize = 1;

      for (int d = 0; d < ndims; d++) {
        mem_start[d] = 0;
        mem_count[d] = dims_out[d];
        totalVariableSize *= mem_count[d];
      }

      var->setSize(totalVariableSize);
      if (CDF::allocateData(type, &var->data, var->getSize())) {
        throw(__LINE__);
      }
      var->setType(type);
      hid_t HDF5_memspace = H5Screate_simple(ndims, mem_count.data(), NULL);
      H5Sselect_hyperslab(HDF5_memspace, H5S_SELECT_SET, mem_start.data(), NULL, mem_count.data(), NULL);
      H5Sselect_hyperslab(HDF5_dataspace, H5S_SELECT_SET, mem_start.data(), NULL, mem_count.data(), NULL);
      hid_t datasetType = cdfTypeToHDFType(type);
      // datasetType
      H5Dread(datasetID, datasetType, HDF5_memspace, HDF5_dataspace, H5P_DEFAULT, var->data);

      /* if(type==CDF_USHORT)
        {
          for(size_t j=0;j<var->getSize();j++){
            unsigned short a=((unsigned short*)(var->data))[j];
            unsigned char p1=a;
            unsigned char p2=a/256;
            a=p1*256+p2;
            ((unsigned short*)(var->data))[j]=a;
          }
      }*/

      H5Sclose(HDF5_memspace);
      H5Sclose(HDF5_dataspace);
      H5Dclose(datasetID);
    } else {
      CDBError("Unable to find dataset id for variable %s", varName.c_str());
      status = -1;
    }
  } else {
    CDBError("Unable to find group id");
  }
  closeH5GroupByName(var->name.c_str());
  return status;
}

void CDFHDF5Reader::enableKNMIHDF5toCFConversion() {
  b_EnableKNMIHDF5toCFConversion = true;
  b_EnableODIMHDF5toCFConversion = true;
}

void CDFHDF5Reader::enableKNMIHDF5UseEndTime() { CDFHDF5Reader::b_KNMIHDF5UseEndTime = true; }

void CDFHDF5Reader::enableKNMIHDF5LightningGrid() { b_KNMIHDF5LightningGrid = true; }

int CDFHDF5Reader::convertNWCSAFtoCF() {
  if (cdfObject->getAttributeNE("PROJECTION") == NULL) {
    // Silently SKIP, this is not NWC SAF data.
    return 0;
  };

  bool dimsDone = false;
  for (size_t j = 0; j < cdfObject->variables.size(); j++) {
    cdfObject->variables[j]->setAttributeText("ADAGUC_SKIP", "true");
    std::string projectionString = "";
    try {
      if (CT::toLowerCase(cdfObject->variables[j]->getAttributeThrows("CLASS")->toString()) == "image") {
        cdfObject->variables[j]->removeAttribute("ADAGUC_SKIP");
        CDBDebug("Variable %s is an IMAGE", cdfObject->variables[j]->name.c_str());
        if (dimsDone == false) {

          float fXGEO_UP_LEFT[1];
          float fYGEO_UP_LEFT[1];
          float fXGEO_LOW_RIGHT[1];
          float fYGEO_LOW_RIGHT[1];

          std::string timeString = "";

          CDF::Attribute *NOMINAL_PRODUCT_TIME = cdfObject->getAttributeNE("NOMINAL_PRODUCT_TIME");
          if (NOMINAL_PRODUCT_TIME != NULL) {
            timeString = NOMINAL_PRODUCT_TIME->toString();
          } else {
            CDBError("NOMINAL_PRODUCT_TIME  not found");
            return 1;
          }
          CDF::Attribute *PROJECTION = cdfObject->getAttributeNE("PROJECTION");
          if (PROJECTION != NULL) {
            projectionString = PROJECTION->toString();
          } else {
            CDBError("PROJECTION  not found");
            return 1;
          }
          CDF::Attribute *XGEO_UP_LEFT = cdfObject->getAttributeNE("XGEO_UP_LEFT");
          if (XGEO_UP_LEFT != NULL) {
            XGEO_UP_LEFT->getData(fXGEO_UP_LEFT, 1);
          } else {
            CDBError("XGEO_UP_LEFT not found");
            return 1;
          }
          CDF::Attribute *YGEO_UP_LEFT = cdfObject->getAttributeNE("YGEO_UP_LEFT");
          if (YGEO_UP_LEFT != NULL) {
            YGEO_UP_LEFT->getData(fYGEO_UP_LEFT, 1);
          } else {
            CDBError("YGEO_UP_LEFT not found");
            return 1;
          }
          CDF::Attribute *XGEO_LOW_RIGHT = cdfObject->getAttributeNE("XGEO_LOW_RIGHT");
          if (XGEO_LOW_RIGHT != NULL) {
            XGEO_LOW_RIGHT->getData(fXGEO_LOW_RIGHT, 1);
          } else {
            CDBError("XGEO_LOW_RIGHT not found");
            return 1;
          }
          CDF::Attribute *YGEO_LOW_RIGHT = cdfObject->getAttributeNE("YGEO_LOW_RIGHT");
          if (YGEO_LOW_RIGHT != NULL) {
            YGEO_LOW_RIGHT->getData(fYGEO_LOW_RIGHT, 1);
          } else {
            CDBError("YGEO_LOW_RIGHT not found");
            return 1;
          }
          CDBDebug("NOMINAL_PRODUCT_TIME = %s", timeString.c_str());
          CDBDebug("PROJECTION = %s", projectionString.c_str());
          CDBDebug("XGEO_UP_LEFT = %f", fXGEO_UP_LEFT[0]);
          CDBDebug("YGEO_UP_LEFT = %f", fYGEO_UP_LEFT[0]);
          CDBDebug("XGEO_LOW_RIGHT = %f", fXGEO_LOW_RIGHT[0]);
          CDBDebug("YGEO_LOW_RIGHT = %f", fYGEO_LOW_RIGHT[0]);

          CDF::Dimension *dimX = cdfObject->variables[j]->dimensionlinks[1];
          CDF::Dimension *dimY = cdfObject->variables[j]->dimensionlinks[0];
          CDF::Variable *varX = cdfObject->getVariableNE(dimX->name.c_str());
          CDF::Variable *varY = cdfObject->getVariableNE(dimY->name.c_str());

          if (varX == NULL) {
            CDBError("XDimension not found");
            return 1;
          }
          if (varY == NULL) {
            CDBError("YDimension not found");
            return 1;
          }

          if (CDF::allocateData(varX->currentType, &varX->data, dimX->length)) {
            throw(__LINE__);
          }
          if (CDF::allocateData(varY->currentType, &varY->data, dimY->length)) {
            throw(__LINE__);
          }

          varX->setName("x");
          varY->setName("y");
          dimX->setName("x");
          dimY->setName("y");

          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("Creating virtual dimensions x and y");
          }

          double cellSizeX = (fXGEO_LOW_RIGHT[0] - fXGEO_UP_LEFT[0]) / float(dimX->length);
          double cellSizeY = (fYGEO_LOW_RIGHT[0] - fYGEO_UP_LEFT[0]) / float(dimY->length);
          double offsetX = fXGEO_UP_LEFT[0];
          double offsetY = fYGEO_UP_LEFT[0];

          CDBDebug("Cellsize X = %f", cellSizeX);
          CDBDebug("Cellsize Y = %f", cellSizeY);

          for (size_t j = 0; j < dimX->length; j = j + 1) {
            double x = offsetX + (double(j)) * cellSizeX + cellSizeX / 2;
            ((double *)varX->data)[j] = x;
          }

          for (size_t j = 0; j < dimY->length; j = j + 1) {
            double y = offsetY + (float(j)) * cellSizeY + cellSizeY / 2;
            ((double *)varY->data)[j] = y;
          }

          CDF::Variable *projection = NULL;
          projection = cdfObject->getVariableNE("projection");
          if (projection == NULL) {
            projection = new CDF::Variable();
            cdfObject->addVariable(projection);
            projection->setName("projection");
            projection->currentType = CDF_CHAR;
            projection->nativeType = CDF_CHAR;
            projection->isDimension = false;
          }
          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("CProj4ToCF");
          }
          CProj4ToCF proj4ToCF;
          proj4ToCF.convertProjToCF(projection, projectionString.c_str());
          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("/CProj4ToCF");
          }
          CDF::Attribute *proj4_params = projection->getAttributeNE("proj4_params");
          if (proj4_params == NULL) {
            proj4_params = new CDF::Attribute();
            projection->addAttribute(proj4_params);
            proj4_params->setName("proj4_params");
          }
          CDBDebug("Setting proj4_params to [%s]", projectionString.c_str());
          proj4_params->setString(projectionString.c_str());

          // Set time dimension
          CDF::Variable *time = new CDF::Variable();
          CDF::Dimension *timeDim = new CDF::Dimension();
          cdfObject->addDimension(timeDim);
          cdfObject->addVariable(time);
          time->setName("time");
          timeDim->setName("time");
          timeDim->length = 1;
          time->currentType = CDF_DOUBLE;
          time->nativeType = CDF_DOUBLE;
          time->isDimension = true;
          CDF::Attribute *time_units = new CDF::Attribute("units", "minutes since 2000-01-01 00:00:00");
          time->addAttribute(time_units);

          CDF::Attribute *standard_name = new CDF::Attribute("standard_name", "time");
          time->addAttribute(standard_name);

          time->dimensionlinks.push_back(timeDim);

          // Set adaguc time
          CTime *ctime = new CTime();
          if (ctime->init(time_units->toString(), "") != 0) {
            CDBError("Could not initialize CTIME: %s", time_units->toString().c_str());
            return 1;
          }
          double offset;
          try {
            offset = ctime->dateToOffset(ctime->freeDateStringToDate(timeString.c_str()));
          } catch (int e) {
            std::string message = CTime::getErrorMessage(e);
            CDBError("CTime Exception %s", message.c_str());
            delete ctime;
            return 1;
          }

          time->setSize(1);
          if (CDF::allocateData(time->currentType, &time->data, time->getSize())) {
            throw(__LINE__);
          }
          ((double *)time->data)[0] = offset;
          if (status != 0) {
            CDBError("Could not initialize time: %s", timeString.c_str());
            delete ctime;
            return 1;
          }
          delete ctime;

          dimsDone = true;
        }
        CDF::Attribute *grid_mapping = new CDF::Attribute("grid_mapping", "projection");
        cdfObject->variables[j]->addAttribute(grid_mapping);

        cdfObject->variables[j]->dimensionlinks.insert(cdfObject->variables[j]->dimensionlinks.begin(), 1, cdfObject->getDimensionThrows("time"));

        // Scale and offset

        CDF::Attribute *SCALING_FACTOR = cdfObject->variables[j]->getAttributeNE("SCALING_FACTOR");
        CDF::Attribute *OFFSET = cdfObject->variables[j]->getAttributeNE("OFFSET");
        if (SCALING_FACTOR != NULL && OFFSET != NULL) {
          float additionFactor[1];
          float multiplicationFactor[1];

          SCALING_FACTOR->getData(multiplicationFactor, 1);
          OFFSET->getData(additionFactor, 1);

          CDF::Attribute *add_offset = new CDF::Attribute();
          add_offset->setName("add_offset");
          add_offset->setData(CDF_FLOAT, additionFactor, 1);
          cdfObject->variables[j]->addAttribute(add_offset);

          CDF::Attribute *scale_factor = new CDF::Attribute();
          scale_factor->setName("scale_factor");
          scale_factor->setData(CDF_FLOAT, multiplicationFactor, 1);
          cdfObject->variables[j]->addAttribute(scale_factor);
        }

        if (cdfObject->variables[j]->getType() == CDF_UBYTE) {
          unsigned char FfillValue = 0;
          CDF::Attribute *fillValue = new CDF::Attribute();
          fillValue->setName("_FillValue");
          fillValue->setData(CDF_UBYTE, &FfillValue, 1);
          cdfObject->variables[j]->addAttribute(fillValue);
        }
      }
    } catch (int e) {
    }
  }
  return 0;
}

int CDFHDF5Reader::convertLSASAFtoCF() {
  if (cdfObject->getAttributeNE("PROJECTION_NAME") == NULL) {
    // Silently SKIP, this is not LSA SAF data.
    return 0;
  };

  bool dimsDone = false;
  for (size_t j = 0; j < cdfObject->variables.size(); j++) {
    cdfObject->variables[j]->setAttributeText("ADAGUC_SKIP", "true");
    std::string projectionString = "";
    try {
      if (CT::toLowerCase(cdfObject->variables[j]->getAttributeThrows("CLASS")->toString()) == "data") {
        cdfObject->variables[j]->removeAttribute("ADAGUC_SKIP");
        if (dimsDone == false) {

          std::string timeString = "";

          CDF::Attribute *SENSING_START_TIME = cdfObject->getAttributeNE("SENSING_START_TIME");
          if (SENSING_START_TIME != NULL) {
            timeString = SENSING_START_TIME->toString();
          } else {
            CDBError("SENSING_START_TIME  not found");
            return 1;
          }
          CDF::Attribute *PROJECTION = cdfObject->getAttributeNE("PROJECTION_NAME");
          if (PROJECTION != NULL) {
            projectionString = PROJECTION->toString();
          } else {
            CDBError("PROJECTION  not found");
            return 1;
          }

          float fXGEO_UP_LEFT;
          fXGEO_UP_LEFT = -922500;
          float fYGEO_UP_LEFT;
          fYGEO_UP_LEFT = 5422500;
          float fXGEO_LOW_RIGHT;
          fXGEO_LOW_RIGHT = 4180500;
          float fYGEO_LOW_RIGHT;
          fYGEO_LOW_RIGHT = 3469500;

          //
          CDF::Dimension *dimX = cdfObject->variables[j]->dimensionlinks[1];
          CDF::Dimension *dimY = cdfObject->variables[j]->dimensionlinks[0];
          CDF::Variable *varX = cdfObject->getVariableNE(dimX->name.c_str());
          CDF::Variable *varY = cdfObject->getVariableNE(dimY->name.c_str());

          if (varX == NULL) {
            CDBError("XDimension not found");
            return 1;
          }
          if (varY == NULL) {
            CDBError("YDimension not found");
            return 1;
          }

          if (CDF::allocateData(varX->currentType, &varX->data, dimX->length)) {
            throw(__LINE__);
          }
          if (CDF::allocateData(varY->currentType, &varY->data, dimY->length)) {
            throw(__LINE__);
          }

          varX->setName("x");
          varY->setName("y");
          dimX->setName("x");
          dimY->setName("y");

          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("Creating virtual dimensions x and y");
          }

          double cellSizeX = (fXGEO_LOW_RIGHT - fXGEO_UP_LEFT) / float(dimX->length);
          double cellSizeY = (fYGEO_LOW_RIGHT - fYGEO_UP_LEFT) / float(dimY->length);
          double offsetX = fXGEO_UP_LEFT;
          double offsetY = fYGEO_UP_LEFT;

          CDBDebug("Cellsize X = %f", cellSizeX);
          CDBDebug("Cellsize Y = %f", cellSizeY);

          for (size_t j = 0; j < dimX->length; j = j + 1) {
            double x = offsetX + (double(j)) * cellSizeX + cellSizeX / 2;
            ((double *)varX->data)[j] = x;
          }

          for (size_t j = 0; j < dimY->length; j = j + 1) {
            double y = offsetY + (float(j)) * cellSizeY + cellSizeY / 2;
            ((double *)varY->data)[j] = y;
          }

          CDF::Variable *projection = NULL;
          projection = cdfObject->getVariableNE("projection");
          if (projection == NULL) {
            projection = new CDF::Variable();
            cdfObject->addVariable(projection);
            projection->setName("projection");
            projection->currentType = CDF_CHAR;
            projection->nativeType = CDF_CHAR;
            projection->isDimension = false;
          }
          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("CProj4ToCF");
          }
          CProj4ToCF proj4ToCF;
          proj4ToCF.convertProjToCF(projection, projectionString.c_str());
          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("/CProj4ToCF");
          }
          CDF::Attribute *proj4_params = projection->getAttributeNE("proj4_params");
          if (proj4_params == NULL) {
            proj4_params = new CDF::Attribute();
            projection->addAttribute(proj4_params);
            proj4_params->setName("proj4_params");
          }
          proj4_params->setString("+proj=geos +a=6378169.0 +b=6356583.8 +lon_0=0.0 +h=35785831.0");

          // Set time dimension

          CDF::Variable *time = new CDF::Variable();
          CDF::Dimension *timeDim = new CDF::Dimension();
          cdfObject->addDimension(timeDim);
          cdfObject->addVariable(time);
          time->setName("time");
          timeDim->setName("time");
          timeDim->length = 1;
          time->currentType = CDF_DOUBLE;
          time->nativeType = CDF_DOUBLE;
          time->isDimension = true;
          CDF::Attribute *time_units = new CDF::Attribute("units", "minutes since 2000-01-01 00:00:00");
          time->addAttribute(time_units);

          CDF::Attribute *standard_name = new CDF::Attribute("standard_name", "time");
          time->addAttribute(standard_name);

          time->dimensionlinks.push_back(timeDim);

          // Set adaguc time
          CTime *ctime = new CTime();
          if (ctime->init(time_units->toString(), "") != 0) {
            CDBError("Could not initialize CTIME: %s", time_units->toString().c_str());
            return 1;
          }
          double offset;
          try {
            offset = ctime->dateToOffset(ctime->freeDateStringToDate(timeString.c_str()));
          } catch (int e) {
            std::string message = CTime::getErrorMessage(e);
            CDBError("CTime Exception %s", message.c_str());
            delete ctime;
            return 1;
          }

          time->setSize(1);
          if (CDF::allocateData(time->currentType, &time->data, time->getSize())) {
            throw(__LINE__);
          }
          ((double *)time->data)[0] = offset;
          if (status != 0) {
            CDBError("Could not initialize time: %s", timeString.c_str());
            delete ctime;
            return 1;
          }
          delete ctime;

          dimsDone = true;
        }
        CDF::Attribute *grid_mapping = new CDF::Attribute("grid_mapping", "projection");
        cdfObject->variables[j]->addAttribute(grid_mapping);

        cdfObject->variables[j]->dimensionlinks.insert(cdfObject->variables[j]->dimensionlinks.begin(), 1, cdfObject->getDimensionThrows("time"));

        // Scale and offset

        CDF::Attribute *SCALING_FACTOR = cdfObject->variables[j]->getAttributeNE("SCALING_FACTOR");
        CDF::Attribute *OFFSET = cdfObject->variables[j]->getAttributeNE("OFFSET");
        if (SCALING_FACTOR != NULL && OFFSET != NULL) {
          float additionFactor[1];
          float multiplicationFactor[1];

          if (SCALING_FACTOR->size() == 1) {
            SCALING_FACTOR->getData(multiplicationFactor, 1);
            CDF::Attribute *scale_factor = new CDF::Attribute();
            scale_factor->setName("scale_factor");
            scale_factor->setData(CDF_FLOAT, multiplicationFactor, 1);
            cdfObject->variables[j]->addAttribute(scale_factor);
          }

          // FOR LSA, scaling factor should be inversed. This is probably an error in the LSA files!
          if (SCALING_FACTOR->size() == 2) {
            SCALING_FACTOR->getData(multiplicationFactor, 1);
            if (multiplicationFactor[0] != 0) {
              multiplicationFactor[0] = 1 / multiplicationFactor[0];
              CDF::Attribute *scale_factor = new CDF::Attribute();
              scale_factor->setName("scale_factor");
              scale_factor->setData(CDF_FLOAT, multiplicationFactor, 1);
              cdfObject->variables[j]->addAttribute(scale_factor);
            }
          }

          if (OFFSET->size() == 1) {
            OFFSET->getData(additionFactor, 1);
            CDF::Attribute *add_offset = new CDF::Attribute();
            add_offset->setName("add_offset");
            add_offset->setData(CDF_FLOAT, additionFactor, 1);
            cdfObject->variables[j]->addAttribute(add_offset);
          }
        }

        CDF::Attribute *UNITS = cdfObject->variables[j]->getAttributeNE("UNITS");
        if (UNITS != NULL) {
          cdfObject->variables[j]->setAttributeText("units", UNITS->toString().c_str());
        }

        CDF::Attribute *MISSING_VALUE = cdfObject->variables[j]->getAttributeNE("MISSING_VALUE");
        if (MISSING_VALUE != NULL) {
          MISSING_VALUE->setName("_FillValue");
        } else if (cdfObject->variables[j]->getType() == CDF_UBYTE) {
          unsigned char FfillValue = 0;
          CDF::Attribute *fillValue = new CDF::Attribute();
          fillValue->setName("_FillValue");
          fillValue->setData(CDF_UBYTE, &FfillValue, 1);
          cdfObject->variables[j]->addAttribute(fillValue);
        }
      }
    } catch (int e) {
    }
  }
  return 0;
}

int CDFHDF5Reader::readAttributes(std::vector<CDF::Attribute *> &attributes, hid_t HDF5_group) {
  hid_t HDF5_attr_class, HDF5_attribute;
  int dNumAttributes = H5Aget_num_attrs(HDF5_group);
  for (int j = 0; j < dNumAttributes; j++) {
    HDF5_attribute = H5Aopen_idx(HDF5_group, j);
    size_t attNameSize = H5Aget_name(HDF5_attribute, 0, NULL);
    attNameSize++;
    if (attNameSize > 1023) {
      CDBError("Attribute name too long: %lu characters", attNameSize);

      throw(__LINE__);
    }
    char attName[1024];
    H5Aget_name(HDF5_attribute, attNameSize, attName);
    hid_t HDF5_attr_type = H5Aget_type(HDF5_attribute);
    HDF5_attr_class = H5Tget_class(HDF5_attr_type);
    // Read H5T_INTEGER Attribute
    if (HDF5_attr_class == H5T_INTEGER && 1 == 1) {
      hid_t HDF5_attr_memtype = H5Tget_native_type(HDF5_attr_type, H5T_DIR_ASCEND);
      hsize_t stSize = H5Aget_storage_size(HDF5_attribute) / sizeof(int);
      CDF::Attribute *attr = new CDF::Attribute();
      attributes.push_back(attr);
      attr->setName(attName);

      attr->type = typeConversion(HDF5_attr_memtype);
      attr->length = stSize;
      if (attr->length == 0) attr->length = 1; // TODO
      if (CDF::allocateData(attr->type, &attr->data, attr->length + 1) != 0) {
        CDBError("Unable to allocateData for attribute %s", attr->name.c_str());
        throw(__LINE__);
      }

      status = H5Aread(HDF5_attribute, HDF5_attr_memtype, attr->data);

      status = H5Tclose(HDF5_attr_memtype);
    }

    if (HDF5_attr_class == H5T_FLOAT && 1 == 1) {
      hid_t HDF5_attr_memtype = H5Tget_native_type(HDF5_attr_type, H5T_DIR_ASCEND);
      hsize_t stSize = H5Aget_storage_size(HDF5_attribute) / sizeof(float);
      CDF::Attribute *attr = new CDF::Attribute();
      attr->setName(attName);
      attr->type = CDF_FLOAT;
      attr->length = stSize;
      if (CDF::allocateData(attr->type, &attr->data, attr->length + 1)) {
        throw(__LINE__);
      }

      status = H5Aread(HDF5_attribute, H5T_NATIVE_FLOAT, attr->data);
      attributes.push_back(attr);
      status = H5Tclose(HDF5_attr_memtype);
    }
    if (HDF5_attr_class == H5T_STRING) {
      hid_t HDF5_attr_memtype = H5Tget_native_type(HDF5_attr_type, H5T_DIR_ASCEND);

      bool isVariableLength = (H5Tis_variable_str(HDF5_attr_memtype) > 0);
      CDF::Attribute *attr = new CDF::Attribute();
      attr->setName(attName);
      attr->type = CDF_CHAR;
      if (!isVariableLength) {
        hsize_t stSize = H5Aget_storage_size(HDF5_attribute) * sizeof(char);
        attr->length = stSize;
        if (CDF::allocateData(attr->type, &attr->data, attr->length + 1)) {
          throw(__LINE__);
        }
        status = H5Aread(HDF5_attribute, HDF5_attr_type, attr->data);
        size_t stringLength = strlen(attr->toString().c_str());
        if (attr->length > stringLength) attr->length = stringLength + 1;
        ((char *)attr->data)[attr->length] = '\0';
      } else {
        hid_t space = H5Aget_space(HDF5_attribute);
        hsize_t dims[1] = {1};
        int length = dims[0] * sizeof(char *);
        char **rdata = (char **)malloc(length);
        status = H5Aread(HDF5_attribute, HDF5_attr_type, rdata);
        if (status != -1) {
          attr->length = strlen(rdata[0]);
          if (CDF::allocateData(attr->type, &attr->data, attr->length + 1)) {
            throw(__LINE__);
          }
          memcpy((char *)attr->data, rdata[0], strlen(rdata[0]));
          H5Dvlen_reclaim(HDF5_attr_type, space, H5P_DEFAULT, rdata);
          free(rdata);
        }
        H5Sclose(space);
      }

      attributes.push_back(attr);
      status = H5Tclose(HDF5_attr_memtype);
    }

    H5Tclose(HDF5_attr_type);
    H5Aclose(HDF5_attribute);
  }
  return 0;
}

int CDFHDF5Reader::convertKNMIHDF5toCF() {

  CDF::Variable *geo = cdfObject->getVariableNE("geographic");
  if (geo == NULL) {
    return 2;
  }

  // Fill in dim ranges
  std::string variableName = CT::printf("image1%simage_data", CCDFHDF5IO_GROUPSEPARATOR);
  CDF::Variable *var = cdfObject->getVariableNE(variableName.c_str());
  geo = cdfObject->getVariableNE("geographic");
  if (geo == NULL) {
    CDBError("variable geographic not found");
    return 0;
  }
  variableName = CT::printf("geographic%smap_projection", CCDFHDF5IO_GROUPSEPARATOR);
  CDF::Variable *proj = cdfObject->getVariableNE(variableName.c_str());
  if (proj == NULL) {
    CDBError("variable geographic.map_projection not found");
    return 1;
  }
  CDF::Attribute *cellsizeXattr = geo->getAttributeNE("geo_pixel_size_x");
  CDF::Attribute *cellsizeYattr = geo->getAttributeNE("geo_pixel_size_y");
  CDF::Attribute *offsetXattr = geo->getAttributeNE("geo_column_offset");
  CDF::Attribute *offsetYattr = geo->getAttributeNE("geo_row_offset");
  CDF::Attribute *proj4attr = proj->getAttributeNE("projection_proj4_params");
  if (cellsizeXattr == NULL || cellsizeYattr == NULL || offsetXattr == NULL || offsetYattr == NULL || proj4attr == NULL) {
    CDBError("geographic attributes incorrect");
    return 1;
  }
  CDF::Variable *overview = cdfObject->getVariableNE("overview");
  if (overview == NULL) {
    CDBError("variable overview not found");
    return 1;
  }
  CDF::Attribute *product_datetime_start = overview->getAttributeNE("product_datetime_start");
  if (product_datetime_start == NULL) {
    CDBError("attribute product_datetime_start not found");
    return 1;
  }

  CDF::Attribute *product_datetime_end = overview->getAttributeNE("product_datetime_end");
  if (product_datetime_end == NULL) {
    CDBError("attribute product_datetime_end not found");
    return 1;
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Detecting time parameters");
  }
  auto startTime = knmiH5TimeToISOString(product_datetime_start->toString());
  auto endTime = knmiH5TimeToISOString(product_datetime_end->toString());

  if (startTime.empty() || endTime.empty()) {
    CDBError("Could not initialize time");
    return 1;
  }

  /* Add these obtained values in an ADAGUC way to the file */
  CDF::Variable *product = cdfObject->getVariableNE("product");
  if (product == NULL) {
    product = new CDF::Variable();
    product->name = "product";
    product->setType(CDF_BYTE);
    product->setSize(1);
    if (CDF::allocateData(product->currentType, &product->data, 1)) {
      throw(__LINE__);
    }
    cdfObject->addVariable(product);
  }
  product->addAttribute(new CDF::Attribute("validity_start", startTime.c_str()));
  product->addAttribute(new CDF::Attribute("validity_stop", endTime.c_str()));

  /* Try to get additional values*/
  variableName = CT::printf("image1%ssatellite", CCDFHDF5IO_GROUPSEPARATOR);
  CDF::Variable *image1_satellite = cdfObject->getVariableNE(variableName.c_str());
  if (image1_satellite != NULL) {
    CDF::Attribute *image_acquisition_time = image1_satellite->getAttributeNE("image_acquisition_time");
    CDF::Attribute *image_generation_time = image1_satellite->getAttributeNE("image_generation_time");
    if (image_acquisition_time != NULL) {
      auto acquisitionTime = knmiH5TimeToISOString(image_acquisition_time->toString());

      if (acquisitionTime.empty() == false) {
        product->addAttribute(new CDF::Attribute("image1_acquisition_time", acquisitionTime.c_str()));
      }
      auto generationTime = knmiH5TimeToISOString(image_generation_time->toString());
      if (generationTime.empty() == false) {
        product->addAttribute(new CDF::Attribute("image1_generation_time", generationTime.c_str()));
      }
    }
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Detecting boundingbox from iso_dataset");
  }

  /*Fill in bounding box in isodataset*/
  /*
   *                 iso_dataset:max-x = 10.9f ;
   *                iso_dataset:min-x = 0.f ;
   *                iso_dataset:max-y = 56.f ;
   *                iso_dataset:min-y = 48.8f ;
   */
  CDF::Variable *iso_dataset = cdfObject->getVariableNE("iso_dataset");
  if (iso_dataset == NULL) {
    iso_dataset = new CDF::Variable();
    iso_dataset->name = "iso_dataset";
    iso_dataset->setType(CDF_BYTE);
    if (CDF::allocateData(iso_dataset->currentType, &iso_dataset->data, 1)) {
      throw(__LINE__);
    }
    cdfObject->addVariable(iso_dataset);
  }

  try {

    std::string productCornerString = (char *)geo->getAttributeThrows("geo_product_corners")->toString().c_str();

    std::vector<std::string> coords = CT::split(CT::trim(productCornerString), " ");

    if (coords.size() > 6) {
      iso_dataset->addAttribute(new CDF::Attribute("min-x", coords[0].c_str()));
      iso_dataset->addAttribute(new CDF::Attribute("min-y", coords[1].c_str()));
      iso_dataset->addAttribute(new CDF::Attribute("max-x", coords[4].c_str()));
      iso_dataset->addAttribute(new CDF::Attribute("max-y", coords[5].c_str()));
    } else {
      if (CCDFHDF5IO_DEBUG) {
        CDBDebug("geo_product_corners is invalid");
      }
    }
  } catch (int e) {
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Setting global values");
  }

  /* Fill in global values */
  cdfObject->addAttribute(new CDF::Attribute("Conventions", "CF-1.6"));
  cdfObject->addAttribute(new CDF::Attribute("history", "Metadata adjusted by ADAGUC from KNMIHDF5 to NetCDF-CF"));
  try {
    cdfObject->addAttribute(new CDF::Attribute("institution", (char *)overview->getAttributeThrows("dataset_org_descr")->data));
  } catch (int e) {
  }
  try {
    cdfObject->addAttribute(new CDF::Attribute("source", (char *)overview->getAttributeThrows("hdf5_url")->data));
  } catch (int e) {
  }
  try {
    cdfObject->addAttribute(new CDF::Attribute("references", (char *)overview->getAttributeThrows("hdftag_url")->data));
  } catch (int e) {
  }
  try {
    cdfObject->addAttribute(new CDF::Attribute("title", (char *)overview->getAttributeThrows("product_group_title")->data));
  } catch (int e) {
  }

  // Lightning (LGT) files contain discharge events, these are converted to point data (flashes) instead of grids, unless the grids are asked for.
  if (!b_KNMIHDF5LightningGrid && cdfObject->getVariableNE(CT::printf("discharge1%slatitude", CCDFHDF5IO_GROUPSEPARATOR).c_str()) != NULL) {
    return convertKNMIHDF5LGTToCF(b_KNMIHDF5UseEndTime ? endTime : startTime);
  }

  if (var == NULL) return 0;
  CDF::Dimension *dimX = var->dimensionlinks[1];
  CDF::Dimension *dimY = var->dimensionlinks[0];
  CDF::Variable *varX = cdfObject->getVariableNE(dimX->name.c_str());
  CDF::Variable *varY = cdfObject->getVariableNE(dimY->name.c_str());

  if (CDF::allocateData(varX->currentType, &varX->data, dimX->length)) {
    throw(__LINE__);
  }
  if (CDF::allocateData(varY->currentType, &varY->data, dimY->length)) {
    throw(__LINE__);
  }

  varX->setName("x");
  varY->setName("y");
  dimX->setName("x");
  dimY->setName("y");

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Creating virtual dimensions x and y");
  }

  double cellSizeX, cellSizeY, offsetX, offsetY;
  cellsizeXattr->getData(&cellSizeX, 1);
  cellsizeYattr->getData(&cellSizeY, 1);
  offsetXattr->getData(&offsetX, 1);
  offsetYattr->getData(&offsetY, 1);

  for (size_t j = 0; j < dimX->length; j = j + 1) {
    double x = (offsetX + double(j)) * cellSizeX + cellSizeX / 2;
    ((double *)varX->data)[j] = x;
  }

  for (size_t j = 0; j < dimY->length; j = j + 1) {
    double y = (offsetY + float(j)) * cellSizeY + cellSizeY / 2;
    ((double *)varY->data)[j] = y;
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Detecting projection");
  }

  CDF::Variable *projection = NULL;
  projection = cdfObject->getVariableNE("projection");
  if (projection == NULL) {
    projection = new CDF::Variable();
    cdfObject->addVariable(projection);
    projection->setName("projection");
    projection->currentType = CDF_CHAR;
    projection->nativeType = CDF_CHAR;
    if (CDF::allocateData(projection->currentType, &projection->data, 1)) {
      throw(__LINE__);
    }
    projection->isDimension = false;
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("CProj4ToCF");
  }
  CProj4ToCF proj4ToCF;
  proj4ToCF.convertProjToCF(projection, proj4attr->toString().c_str());
  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("/CProj4ToCF");
  }
  CDF::Attribute *proj4_params = projection->getAttributeNE("proj4_params");
  if (proj4_params == NULL) {
    proj4_params = new CDF::Attribute();
    projection->addAttribute(proj4_params);
    proj4_params->setName("proj4_params");
  }

  // Most KNMI files have wrong projection definition, replace nsper by geos,
  std::string projectionString = proj4attr->toString();
  CT::replaceSelf(projectionString, "nsper", "geos");
  proj4_params->setString(projectionString.c_str());

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Set time dimension");
  }
  // Set time dimension
  CDF::Variable *time = new CDF::Variable();
  CDF::Dimension *timeDim = new CDF::Dimension();
  cdfObject->addDimension(timeDim);
  cdfObject->addVariable(time);
  time->setName("time");
  timeDim->setName("time");
  timeDim->length = 1;
  time->currentType = CDF_DOUBLE;
  time->nativeType = CDF_DOUBLE;
  time->isDimension = true;
  CDF::Attribute *time_units = new CDF::Attribute("units", "minutes since 2000-01-01 00:00:00");
  time->addAttribute(time_units);

  CDF::Attribute *standard_name = new CDF::Attribute("standard_name", "time");
  time->addAttribute(standard_name);

  time->dimensionlinks.push_back(timeDim);

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("CTime");
  }
  // Set adaguc time
  CTime ctime;
  if (ctime.init(time_units->toString(), "") != 0) {
    CDBError("Could not initialize CTIME: %s", time_units->toString().c_str());
    return 1;
  }
  double offset;
  if (b_KNMIHDF5UseEndTime) {
    // Use product_datetime_end if explicitly configured
    try {
      offset = ctime.dateToOffset(ctime.stringToDate(endTime));
    } catch (int e) {
      std::string message = CTime::getErrorMessage(e);
      CDBError("CTime Exception %s", message.c_str());

      return 1;
    }
  } else {
    try {
      offset = ctime.dateToOffset(ctime.stringToDate(startTime));
    } catch (int e) {
      std::string message = CTime::getErrorMessage(e);
      CDBError("CTime Exception %s", message.c_str());

      return 1;
    }
  }

  bool isForecastData = false;

  // Try to detect if this is forecast data by checking if image1:image_datetime_valid  exists.
  try {
    cdfObject->getVariableThrows("image1")->getAttributeThrows("image_datetime_valid");
    CDBDebug("This is forecast data");
    isForecastData = true;

    // Create forecast_reference_time variable
    CDF::Variable *forecast_reference_time = new CDF::Variable();
    forecast_reference_time->setName("forecast_reference_time");
    forecast_reference_time->setSize(1);
    forecast_reference_time->setType(CDF_DOUBLE);
    CDF::allocateData(forecast_reference_time->currentType, &forecast_reference_time->data, forecast_reference_time->getSize());
    cdfObject->addVariable(forecast_reference_time);
    forecast_reference_time->setAttributeText("units", time_units->toString().c_str());
    forecast_reference_time->setAttributeText("standard_name", "forecast_reference_time");
    ((double *)forecast_reference_time->data)[0] = offset;

  } catch (int e) {
  }

  int timeLength = 1;

  if (isForecastData) {
    CDF::Attribute *number_image_groups = overview->getAttributeNE("number_image_groups");
    if (number_image_groups != NULL) {
      number_image_groups->getData(&timeLength, 1);
    }
  }

  timeDim->setSize(timeLength);

  time->setSize(timeDim->getSize());
  if (CDF::allocateData(time->currentType, &time->data, time->getSize())) {
    throw(__LINE__);
  }
  for (size_t j = 0; j < timeDim->getSize(); j++) {
    ((double *)time->data)[j] = offset; // This will be filled correctly in at the image looping section
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Time size = %zu", time->getSize());
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("Set grid_mapping for all variables");
  }

  for (size_t j = 0; j < cdfObject->variables.size(); j++) {
    cdfObject->variables[j]->setAttributeText("ADAGUC_SKIP", "true");
  }

  if (isForecastData) {
    CDF::Variable *forecast = new CDF::Variable();
    forecast->setName("forecast");
    forecast->setType(CDF_FLOAT); // Forces new type to float
    forecast->dimensionlinks.push_back(timeDim);
    forecast->dimensionlinks.push_back(dimY);
    forecast->dimensionlinks.push_back(dimX);
    forecast->setAttributeText("grid_mapping", "projection");
    forecastReader = new CustomForecastReader();
    forecast->setCustomReader(forecastReader);
    cdfObject->addVariable(forecast);
  }

  // Loop through all images and set grid_mapping name
  std::string varName;
  size_t variableCounter = 1;

  // This is the image looping section
  {
    do {
      varName = CT::printf("image%zu%simage_data", variableCounter, CCDFHDF5IO_GROUPSEPARATOR);
      var = cdfObject->getVariableNE(varName.c_str());
      if (var != NULL) {
        if (isForecastData == false) var->removeAttribute("ADAGUC_SKIP");

        CDF::Attribute *grid_mapping = new CDF::Attribute();
        grid_mapping->setName("grid_mapping");
        grid_mapping->setString("projection");
        var->addAttribute(grid_mapping);
        var->dimensionlinks.insert(var->dimensionlinks.begin(), 1, timeDim);

        // Set units
        varName = CT::printf("image%zu", variableCounter);
        CDF::Variable *imageN = cdfObject->getVariableNE(varName.c_str());
        if (imageN != NULL) {
          CDF::Attribute *image_geo_parameter = imageN->getAttributeNE("image_geo_parameter");
          if (image_geo_parameter != NULL) {
            var->addAttribute(new CDF::Attribute("units", image_geo_parameter->toString().c_str()));
          }
        }

        // Set no data value
        // Get nodatavalue:
        // Get calibration group: First check if one is defined for specified image number, if not, use from image 1.

        varName = CT::printf("image%zu%scalibration", variableCounter, CCDFHDF5IO_GROUPSEPARATOR);
        CDF::Variable *calibration = cdfObject->getVariableNE(varName.c_str());
        if (calibration == NULL) {
          varName = CT::printf("image%d%scalibration", 1, CCDFHDF5IO_GROUPSEPARATOR);
          calibration = cdfObject->getVariableNE(varName.c_str());
        }

        if (calibration != NULL) {
          CDF::Attribute *calibration_out_of_image = calibration->getAttributeNE("calibration_out_of_image");
          if (calibration_out_of_image != NULL) {
            double dfNodata = 0;
            calibration_out_of_image->getData(&dfNodata, 1);
            {
              CDF::Attribute *noDataAttr = new CDF::Attribute();
              noDataAttr->setName("_FillValue");
              if (CCDFHDF5IO_DEBUG) {
                CDBDebug("%s: Setting type %s", var->name.c_str(), CDF::getCDFDataTypeName(var->currentType).c_str());
              }

              switch (var->currentType) {
              case CDF_CHAR: {
                char nodata = (char)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_BYTE: {
                char nodata = (char)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_UBYTE: {
                unsigned char nodata = (unsigned char)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_SHORT: {
                short nodata = (short)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_USHORT: {
                unsigned short nodata = (unsigned short)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_INT: {
                int nodata = (int)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_UINT: {
                unsigned int nodata = (unsigned int)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_FLOAT: {
                float nodata = (float)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              case CDF_DOUBLE: {
                double nodata = (double)dfNodata;
                noDataAttr->setData(var->currentType, &nodata, 1);
              }; break;
              }
              var->addAttribute(noDataAttr);
            }
          }

          // Try to detect calibration_formulas and convert them to scale_factor and add_offset attributes
          CDF::Attribute *calibration_formulas = calibration->getAttributeNE("calibration_formulas");
          if (calibration_formulas != NULL) {
            std::string formula = calibration_formulas->toString();
            int rightPartFormulaPos = CT::indexOf(formula, "=");
            int multiplicationSignPos = CT::indexOf(formula, "*");
            int additionSignPos = CT::indexOf(formula, "+");
            if (rightPartFormulaPos != -1 && multiplicationSignPos != -1 && additionSignPos != -1) {

              float multiplicationFactor = CT::toDouble(CT::substring(formula, rightPartFormulaPos + 1, multiplicationSignPos));
              float additionFactor = CT::toDouble(CT::substring(formula, additionSignPos + 1, formula.length()));
              CDF::Attribute *add_offset = new CDF::Attribute();
              add_offset->setName("add_offset");
              add_offset->setData(CDF_FLOAT, &additionFactor, 1);
              var->addAttribute(add_offset);

              CDF::Attribute *scale_factor = new CDF::Attribute();
              scale_factor->setName("scale_factor");
              scale_factor->setData(CDF_FLOAT, &multiplicationFactor, 1);
              var->addAttribute(scale_factor);
            }
          }
        }

        // Try to detect image_datetime_valid for forecast data
        CDF::Attribute *image_datetime_valid = imageN->getAttributeNE("image_datetime_valid");
        if (image_datetime_valid != NULL) {
          std::string datetime_valid = image_datetime_valid->toString();

          auto valid_time_iso_str = knmiH5TimeToISOString(datetime_valid.c_str());
          if (valid_time_iso_str.empty()) {
            CDBError("Could not convert image_datetime_valid to ISO string: %s", datetime_valid.c_str());
            return 1;
          }

          if (CCDFHDF5IO_DEBUG) {
            CDBDebug("image%zu:image_datetime_valid = [%s] is [%s]", variableCounter, datetime_valid.c_str(), valid_time_iso_str.c_str());
          }

          double offset;
          try {
            offset = ctime.dateToOffset(ctime.stringToDate(valid_time_iso_str));
            if (CCDFHDF5IO_DEBUG) {
              CDBDebug("Setting time offset %f for image %zu", offset, variableCounter);
            }
            if (variableCounter - 1 >= time->getSize()) {
              CDBWarning("More images found than specified in overview:number_image_groups, number_image_groups is set to %lu", time->getSize());
            } else {
              ((double *)time->data)[variableCounter - 1] = offset;
            }
          } catch (int e) {
            std::string message = CTime::getErrorMessage(e);
            CDBError("CTime Exception %s", message.c_str());
            return 1;
          }
        }
      }
      variableCounter++;
    } while (var != NULL);
  }

  if (CCDFHDF5IO_DEBUG) {
    CDBDebug("convertKNMIHDF5toCF finished");
  }

  return 0;
}

int CDFHDF5Reader::LGTFlashReader::readData(CDF::Variable *thisVar, size_t *start, size_t *count, ptrdiff_t *) {
  auto it = values.find(thisVar);
  if (it == values.end()) {
    CDBError("No lightning flash values for variable %s", thisVar->name.c_str());
    return 1;
  }
  const std::vector<double> &flashValues = it->second;
  size_t first = 0;
  size_t length = flashValues.size();
  if (start != NULL && count != NULL && !thisVar->dimensionlinks.empty()) {
    // The flash (station) dimension is the last dimension, the other dimensions (time) have length one
    size_t flashDimIndex = thisVar->dimensionlinks.size() - 1;
    first = start[flashDimIndex];
    length = count[flashDimIndex];
  }
  if (first + length > flashValues.size()) {
    CDBError("Requested flashes %zu to %zu of variable %s, only %zu available", first, first + length, thisVar->name.c_str(), flashValues.size());
    return 1;
  }
  thisVar->allocateData(length);
  return CDFCopyData(thisVar->data, thisVar->getType(), const_cast<double *>(flashValues.data()), CDF_DOUBLE, 0, first, length);
}

// event_type codes of the discharges in KNMI HDF5 lightning files
static const int LGT_DISCHARGE_ISOLATED = 0;     // Isolated event, skipped
static const int LGT_DISCHARGE_CC_START = 1;     // Start of a cloud to cloud discharge (old format)
static const int LGT_DISCHARGE_CC_CONTINUE = 2;  // Continuation of a cloud to cloud discharge (old format)
static const int LGT_DISCHARGE_CC_END = 3;       // End of a cloud to cloud discharge (old format)
static const int LGT_DISCHARGE_CG = 4;           // Cloud to ground stroke
static const int LGT_DISCHARGE_CG_RETURN = 5;    // Cloud to ground return stroke
static const int LGT_DISCHARGE_CC = 13;          // Cloud to cloud discharge (new format)

// event_type codes of the lightning points
static const int LGT_EVENT_CC = 1;  // Cloud to cloud
static const int LGT_EVENT_CG = 2;  // Cloud to ground

struct LGTEvent {
  int type;              // LGT_EVENT_CC or LGT_EVENT_CG
  size_t first, last;    // The discharges the event is made of: the same discharge, or the start and end of an old format cloud to cloud discharge
  size_t numDischarges;  // The number of discharges the event is made of
};

/**
 * Converts discharges to lightning events, like KNMI's sesarpcp_lgt.py: ground strokes and return strokes (4, 5) become cloud
 * to ground events, new format cloud to cloud discharges (13) become cloud to cloud events. An old format cloud to cloud
 * discharge, a start (1), continuations (2) and an end (3), becomes one cloud to cloud event. An end without a start becomes a
 * cloud to cloud event of only that discharge. Isolated events (0) and unknown event types are skipped.
 * @return The events, in order of their last discharge
 */
static std::vector<LGTEvent> convertDischargesToEvents(const std::vector<double> &eventType) {
  std::vector<LGTEvent> events;
  // Unlike sesarpcp_lgt.py, an end uses up its start: another end without a new start is not paired with the same start again
  bool hasStart = false;
  size_t start = 0, numContinuations = 0;
  for (size_t discharge = 0; discharge < eventType.size(); discharge++) {
    switch (int(eventType[discharge])) {
    case LGT_DISCHARGE_ISOLATED:
      break;
    case LGT_DISCHARGE_CC_START:
      hasStart = true;
      start = discharge;
      numContinuations = 0;
      break;
    case LGT_DISCHARGE_CC_CONTINUE:
      numContinuations++;
      break;
    case LGT_DISCHARGE_CC_END:
      if (hasStart) {
        events.push_back({LGT_EVENT_CC, start, discharge, numContinuations + 2});
      } else {
        events.push_back({LGT_EVENT_CC, discharge, discharge, 1});
      }
      hasStart = false;
      numContinuations = 0;
      break;
    case LGT_DISCHARGE_CG:
    case LGT_DISCHARGE_CG_RETURN:
      events.push_back({LGT_EVENT_CG, discharge, discharge, 1});
      break;
    case LGT_DISCHARGE_CC:
      events.push_back({LGT_EVENT_CC, discharge, discharge, 1});
      break;
    default:
      CDBWarning("Skipping discharge %zu with unknown event_type %g", discharge, eventType[discharge]);
    }
  }
  return events;
}

static int readAsDoubles(CDF::Variable *var, std::vector<double> &values) {
  if (var->readData(CDF_DOUBLE) != 0) {
    CDBError("Unable to read %s", var->name.c_str());
    return 1;
  }
  values.assign((double *)var->data, (double *)var->data + var->getSize());
  var->freeData();
  return 0;
}

/**
 * KNMI HDF5 lightning (LGT) files have a discharge1 group with one entry per discharge (latitude, longitude, current,
 * event_type, time_offset, ...). This converts that group to ADAGUC point data (featureType=point) with one point per
 * lightning event, like KNMI's sesarpcp_lgt.py (see convertDischargesToEvents). The event_type of an event is 1 (cloud to
 * cloud) or 2 (cloud to ground). An event is placed at the middle of its first and last discharge, and its time_offset is the
 * middle of theirs: for all but old format cloud to cloud discharges these are the same discharge. The other variables are
 * those of its first discharge. The new variable discharge1.number_of_discharges has the number of discharges in the event.
 *
 * latitude/longitude become lat/lon, the discharge dimension becomes the station dimension and each discharge variable gets
 * a time dimension so it can be served as a point layer. All other variables, including the image grids, are skipped: a
 * file is either point or grid data.
 * @param isoTime The ISO8601 time to use for the time dimension
 */
int CDFHDF5Reader::convertKNMIHDF5LGTToCF(const std::string &isoTime) {
  const std::string groupPrefix = CT::printf("discharge1%s", CCDFHDF5IO_GROUPSEPARATOR);
  CDF::Variable *latVar = cdfObject->getVariableNE((groupPrefix + "latitude").c_str());
  CDF::Variable *lonVar = cdfObject->getVariableNE((groupPrefix + "longitude").c_str());
  if (latVar == NULL || lonVar == NULL || latVar->dimensionlinks.size() != 1 || lonVar->dimensionlinks.size() != 1 ||
      latVar->dimensionlinks[0] != lonVar->dimensionlinks[0]) {
    CDBError("Expected one dimensional %slatitude and %slongitude variables with the same dimension", groupPrefix.c_str(), groupPrefix.c_str());
    return 1;
  }

  CTime ctime;
  const char *timeUnits = "minutes since 2000-01-01 00:00:00";
  if (ctime.init(timeUnits, "") != 0) {
    CDBError("Could not initialize CTIME: %s", timeUnits);
    return 1;
  }
  double timeOffset;
  try {
    timeOffset = ctime.dateToOffset(ctime.stringToDate(isoTime));
  } catch (int e) {
    CDBError("CTime Exception %s", CTime::getErrorMessage(e).c_str());
    return 1;
  }
  CDF::Variable *timeVar = cdfObject->getDimVarOrCreate("time", 1, CDF_DOUBLE);
  timeVar->allocateData();
  ((double *)timeVar->data)[0] = timeOffset;
  timeVar->setAttributeText("units", timeUnits);
  timeVar->setAttributeText("standard_name", "time");
  CDF::Dimension *timeDim = timeVar->dimensionlinks[0];

  // The discharge dimension is the station dimension of the point data
  CDF::Dimension *dischargeDim = latVar->dimensionlinks[0];
  CDF::Variable *dischargeDimVar = cdfObject->getVariableNE(dischargeDim->name.c_str());
  if (dischargeDimVar != NULL) dischargeDimVar->setName("station");
  dischargeDim->setName("station");

  // A file without discharges has one placeholder entry (all zeros, at 0N 0E), which is not a discharge
  int numberOfDischarges = -1;
  CDF::Variable *dischargeGroup = cdfObject->getVariableNE("discharge1");
  CDF::Attribute *numberOfDischargesAttr = dischargeGroup != NULL ? dischargeGroup->getAttributeNE("number_discharges") : NULL;
  if (numberOfDischargesAttr != NULL) numberOfDischargesAttr->getData(&numberOfDischarges, 1);

  std::vector<CDF::Variable *> dischargeVariables;
  for (auto *var: cdfObject->variables) {
    if (var->isDimension || var == latVar || var == lonVar) continue;
    if (var->name.starts_with(groupPrefix) && var->dimensionlinks.size() == 1 && var->dimensionlinks[0] == dischargeDim) {
      dischargeVariables.push_back(var);
    } else {
      var->setAttributeText("ADAGUC_SKIP", "true");
    }
  }
  CDF::Variable *numberOfDischargesVar = cdfObject->addVariable(new CDF::Variable(groupPrefix + "number_of_discharges", CDF_INT, {dischargeDim}, false));
  numberOfDischargesVar->setAttributeText("long_name", "Number of discharges in the lightning event");

  if (convertKNMIHDF5LGTDischargesToFlashes(groupPrefix, numberOfDischarges != 0, latVar, lonVar, dischargeVariables, numberOfDischargesVar) != 0) {
    return 1;
  }

  latVar->setName("lat");
  lonVar->setName("lon");
  dischargeVariables.push_back(numberOfDischargesVar);
  for (auto *var: dischargeVariables) {
    var->dimensionlinks.insert(var->dimensionlinks.begin(), timeDim);
  }

  cdfObject->setAttributeText("featureType", "point");
  return 0;
}

/**
 * Replaces the discharges by lightning events, see convertKNMIHDF5LGTToCF. The lat, lon and discharge variables, and
 * numberOfDischargesVar, are read from memory afterwards and the discharge dimension gets the number of events as length.
 * @param hasDischarges false for a file without discharges: it has no events
 */
int CDFHDF5Reader::convertKNMIHDF5LGTDischargesToFlashes(const std::string &groupPrefix, bool hasDischarges, CDF::Variable *latVar, CDF::Variable *lonVar,
                                                          const std::vector<CDF::Variable *> &dischargeVariables, CDF::Variable *numberOfDischargesVar) {
  CDF::Variable *eventTypeVar = cdfObject->getVariableNE((groupPrefix + "event_type").c_str());
  CDF::Variable *timeOffsetVar = cdfObject->getVariableNE((groupPrefix + "time_offset").c_str());
  if (std::find(dischargeVariables.begin(), dischargeVariables.end(), eventTypeVar) == dischargeVariables.end() ||
      std::find(dischargeVariables.begin(), dischargeVariables.end(), timeOffsetVar) == dischargeVariables.end()) {
    CDBError("Expected %sevent_type and %stime_offset to convert the discharges to lightning events", groupPrefix.c_str(), groupPrefix.c_str());
    return 1;
  }

  std::vector<double> lat, lon;
  std::map<const CDF::Variable *, std::vector<double>> dischargeValues;
  if (hasDischarges) {
    if (readAsDoubles(latVar, lat) != 0 || readAsDoubles(lonVar, lon) != 0) return 1;
    for (auto *var: dischargeVariables) {
      if (readAsDoubles(var, dischargeValues[var]) != 0) return 1;
      if (dischargeValues[var].size() != lat.size()) {
        CDBError("%s has %zu values, expected %zu", var->name.c_str(), dischargeValues[var].size(), lat.size());
        return 1;
      }
    }
  }
  const std::vector<double> &eventType = dischargeValues[eventTypeVar];
  const std::vector<double> &seconds = dischargeValues[timeOffsetVar];

  auto events = convertDischargesToEvents(eventType);

  lgtFlashReader = std::make_unique<LGTFlashReader>();
  auto &eventValues = lgtFlashReader->values;
  // Every variable gets a (possibly empty) list of event values
  for (auto *var: dischargeVariables) eventValues[var];
  eventValues[latVar];
  eventValues[lonVar];
  eventValues[numberOfDischargesVar];
  for (const auto &event: events) {
    // Position and time are the middle of the first and last discharge, the other variables are those of the first discharge
    eventValues[latVar].push_back((lat[event.first] + lat[event.last]) / 2);
    eventValues[lonVar].push_back((lon[event.first] + lon[event.last]) / 2);
    for (auto *var: dischargeVariables) {
      double value = dischargeValues[var][event.first];
      if (var == eventTypeVar) value = event.type;
      if (var == timeOffsetVar) value = (seconds[event.first] + seconds[event.last]) / 2;
      eventValues[var].push_back(value);
    }
    eventValues[numberOfDischargesVar].push_back(event.numDischarges);
  }

  CDF::Dimension *dischargeDim = latVar->dimensionlinks[0];
  dischargeDim->setSize(events.size());
  CDF::Variable *dischargeDimVar = cdfObject->getVariableNE(dischargeDim->name.c_str());
  if (dischargeDimVar != NULL) {
    dischargeDimVar->allocateData(events.size());
    for (size_t j = 0; j < events.size(); j++) ((double *)dischargeDimVar->data)[j] = j;
  }

  for (auto &[constVar, values]: eventValues) {
    CDF::Variable *var = const_cast<CDF::Variable *>(constVar);
    var->freeData();
    var->setCDFReaderPointer(NULL);
    var->setCustomReader(lgtFlashReader.get());
  }
  return 0;
}
