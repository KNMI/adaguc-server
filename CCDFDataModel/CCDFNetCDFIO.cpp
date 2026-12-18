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

#include "CCDFNetCDFIO.h"
#include "CStopWatch.h"
#include "CDFCopyData.h"
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <cstdint>
#include "traceTimings/traceTimings.h"


#define CDFNetCDFGroupSeparator "/"

static const bool CCDFNETCDFIO_DEBUG = false;
static const bool CCDFNETCDFIO_DEBUG_OPEN = false;
static const bool CCDFNETCDFWRITER_DEBUG = false;

/**
 * The size in bytes of the chunk cache asked with the environment variable ADAGUC_CHUNK_CACHE_MB (megabytes),
 * or 0 when it is not set or not a whole number above 0: then the default of the NetCDF library is kept.
 */
static size_t getChunkCacheSizeFromEnvironment() {
  const char *value = getenv("ADAGUC_CHUNK_CACHE_MB");
  if (value == nullptr || value[0] == '\0') return 0;
  const size_t megabyte = 1024 * 1024;
  char *end = nullptr;
  errno = 0;
  unsigned long long megabytes = strtoull(value, &end, 10);
  // strtoull accepts a sign and wraps a negative number around, so only digits are allowed
  bool isNumber = value[0] >= '0' && value[0] <= '9' && *end == '\0' && errno == 0;
  if (!isNumber || megabytes == 0 || megabytes > SIZE_MAX / megabyte) {
    static bool warned = false;
    if (!warned) {
      CDBWarning("ADAGUC_CHUNK_CACHE_MB=%s is not a whole number of megabytes above 0, using the default chunk cache of NetCDF", value);
      warned = true;
    }
    return 0;
  }
  return (size_t)megabytes * megabyte;
}

/**
 * Sets the size of the HDF5 chunk cache for the files opened from here on, when asked with ADAGUC_CHUNK_CACHE_MB.
 *
 * Reading part of a compressed variable decompresses every chunk it touches, and the decompressed chunks are kept in
 * this cache, per variable. When one read touches more chunks than fit, every following read decompresses them again.
 * For example, a model level of a file chunked per vertical column (1 x 90 x 60 x 60) touches every chunk of the
 * variable: a request for 22 levels then decompresses the whole variable 22 times, instead of once.
 *
 * Without the environment variable nothing is changed. The number of slots and the preemption of the library are kept.
 */
static void _setChunkReadCache() {
  size_t requestedSize = getChunkCacheSizeFromEnvironment();
  if (requestedSize == 0) return;
  size_t size = 0, numElements = 0;
  float preemption = 0;
  int status = nc_get_chunk_cache(&size, &numElements, &preemption);
  if (status == NC_NOERR && size != requestedSize) status = nc_set_chunk_cache(requestedSize, numElements, preemption);
  if (status != NC_NOERR) {
    CDBWarning("Unable to set the NetCDF chunk cache to %zu bytes: %s", requestedSize, nc_strerror(status));
  }
}

CDFNetCDFReader::CDFNetCDFReader() : CDFReader() {
  if (CCDFNETCDFIO_DEBUG) {
    CDBDebug("New CDFNetCDFReader");
  }
  root_id = -1;
  keepFileOpen = false;
}
CDFNetCDFReader::~CDFNetCDFReader() { close(); }

void CDFNetCDFReader::enableLonWarp(bool) {}

int CDFNetCDFReader::_readVariableData(CDF::Variable *var, CDFType type) { return _readVariableData(var, type, NULL, NULL, NULL); }

int CDFNetCDFReader::_readVariableData(CDF::Variable *var, CDFType type, size_t *start, size_t *count, ptrdiff_t *stride) {
  int nDims, nVars, nRootAttributes, unlimDimIdP;

  StopWatch_Measure(">CDFNetCDFReader::_readVariableData");

  if (root_id == -1) {
    if (CCDFNETCDFIO_DEBUG_OPEN) {
      CDBDebug("NC_OPEN re-opening %s for %s", fileName.c_str(), var->name.c_str());
    }
    _setChunkReadCache();
    traceTimingsSpanStart(TraceTimingType::FSNCOPEN);
    status = nc_open(fileName.c_str(), NC_NOWRITE, &root_id);
    traceTimingsSpanEnd(TraceTimingType::FSNCOPEN);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_open: ", status);
      return 1;
    }

    status = nc_inq(root_id, &nDims, &nVars, &nRootAttributes, &unlimDimIdP);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq: ", status);
      return 1;
    }

    if (CCDFNETCDFIO_DEBUG_OPEN) {
      CDBDebug("root_id %d", root_id);
      var->id = -1;
      CDBDebug("VARNAME %s id: %d", var->name.c_str(), var->id);
    }

    /*Check if var id is still OK*/
    char name[NC_MAX_NAME + 1];
    nc_type type;
    int ndims;
    int natt;
    int dimids[NC_MAX_VAR_DIMS];
    for (int j = 0; j < nVars; j++) {
      int groupId = _findNCGroupIdForCDFVariable(var->name);
      if (groupId == -1) {
        CDBError("_findNCGroupIdForCDFVariable for %s = -1", var->name.c_str());
        return 1;
      }
      status = nc_inq_var(groupId, j, name, &type, &ndims, dimids, &natt);
      if (var->name == name) {

        var->id = j;
        break;
      }
    }
  }
  if (CCDFNETCDFIO_DEBUG) {
    CDBDebug("reading %s with id %d from file %s", var->name.c_str(), var->id, fileName.c_str());
  }
  int varGroupId = _findNCGroupIdForCDFVariable(var->name);
  if (varGroupId == -1) {
    CDBError("_findNCGroupIdForCDFVariable for %s = -1", var->name.c_str());
    return 1;
  }
  // It is essential that the variable nows which reader can be used to read the data
  var->freeData();

  bool useStartCount = false;
  bool useStriding = false;

  if (start != NULL && count != NULL && stride != NULL) {
    useStartCount = true;
  }

  size_t totalVariableSize = 1;

  if (useStartCount == false) {
    for (size_t i = 0; i < var->dimensionlinks.size(); i++) {
      totalVariableSize *= var->dimensionlinks[i]->length;
    }
  }

  if (useStartCount == true) {
    for (size_t i = 0; i < var->dimensionlinks.size(); i++) {
      totalVariableSize *= count[i]; // stride[i];
      if (count[i] + start[i] > var->dimensionlinks[i]->getSize()) {
        CDBError("Start and count are out of bounds for dim nr [%lu]): dim [%s]: start[%lu], count[%lu], dimensionlinks size[%lu]", i, var->dimensionlinks[i]->name.c_str(), start[i], count[i],
                 var->dimensionlinks[i]->getSize());
        return 1;
      }
      if (stride[i] != 1) {
        useStriding = true;
      }
      if (CCDFNETCDFIO_DEBUG) {
        CDBDebug("%s: [%zu %zu %td]", var->dimensionlinks[i]->name.c_str(), start[i], count[i], stride[i]);
      }
    }
  }

  if (CCDFNETCDFIO_DEBUG) {
    CDBDebug("Setting variable size to %zu", totalVariableSize);
  }
  var->setSize(totalVariableSize);

  if (CCDFNETCDFIO_DEBUG) {
    CDBDebug("Allocating data for variable %s, type: %s, size: %zu", var->name.c_str(), CDF::getCDFDataTypeName(var->currentType).c_str(), var->getSize());
  }
  CDF::allocateData(type, &var->data, var->getSize());

  if (type == CDF_STRING) {
    if (var->isString()) {
      // Mimic CDF_STRING behaviour for a fixed-length char array char(numStrings, stringLength).
      // The string length dimension was removed from var->dimensionlinks, so look it up in the file.
      int dimIds[2];
      size_t stringSize = 0;
      status = nc_inq_vardimid(varGroupId, var->id, dimIds);
      if (status == NC_NOERR) status = nc_inq_dimlen(varGroupId, dimIds[1], &stringSize);
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_dimlen (for CDF_STRING): ", status);
        return 1;
      }
      size_t charStart[2] = {start != NULL ? start[0] : 0, 0};
      size_t charCount[2] = {count != NULL ? count[0] : var->dimensionlinks[0]->getSize(), stringSize};
      ptrdiff_t charStride[2] = {stride != NULL ? stride[0] : 1, 1};
      std::vector<char> tempData(charCount[0] * stringSize);
      status = nc_get_vars_text(varGroupId, var->id, charStart, charCount, charStride, tempData.data());
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vars_text (for CDF_STRING): ", status);
        var->freeData();
        return 1;
      }
      auto strings = static_cast<char **>(var->data);
      for (size_t j = 0; j < charCount[0]; ++j) {
        // strndup handles a string that fills the complete string length and has no terminating zero
        const char *row = tempData.data() + j * stringSize;
        strings[j] = strndup(row, stringSize);
        if (strings[j] == nullptr) {
          var->freeData();
          return 1;
        }
      }
    } else {
      if (useStartCount == true) {
        if (useStriding) {
          if (CCDFNETCDFIO_DEBUG_OPEN) {
            CDBDebug("READ NSCS: [%s]", var->name.c_str());
          }
          status = nc_get_vars_string(varGroupId, var->id, start, count, stride, (char **)var->data);
          if (status != NC_NOERR) {
            CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vars (typeconversion): ", status);
          }
        } else {
          if (CCDFNETCDFIO_DEBUG_OPEN) {
            CDBDebug("READ NSC: [%s]", var->name.c_str());
          }
          status = nc_get_vara_string(varGroupId, var->id, start, count, (char **)var->data);
          if (status != NC_NOERR) {
            CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vara (typeconversion): ", status);
          }
        }
      } else {
        if (CCDFNETCDFIO_DEBUG_OPEN) {
          CDBDebug("READ N: [%s]", var->name.c_str());
        }
        status = nc_get_var_string(varGroupId, var->id, (char **)var->data);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var_string (typeconversion): ", status);
        }
      }
    }
    if (status != NC_NOERR) {
      CDBError("Problem with variable %s of type %s (requested %s):", var->name.c_str(), CDF::getCDFDataTypeName(var->currentType).c_str(), CDF::getCDFDataTypeName(type).c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var: ", status);
      return 1;
    }

    StopWatch_Measure("<CDFNetCDFReader::_readVariableData");
    return 0;
  }

  // Data is requested with another type than requested. We will perform type conversion in the following piece of code.
  if (type != var->nativeType) {
    void *voidData = NULL;
    if (CCDFNETCDFIO_DEBUG) {
      CDBDebug("Allocating data for temp data");
    }

    CDF::allocateData(var->nativeType, &voidData, var->getSize());
    var->setType(type);

    if (CCDFNETCDFIO_DEBUG) {
      CDBDebug("Allocated %zu elements", var->getSize());
    }

    if (useStartCount == true) {
      if (useStriding) {
        if (CCDFNETCDFIO_DEBUG_OPEN) {
          CDBDebug("READ SCS: [%s]", var->name.c_str());
        }
        status = nc_get_vars(varGroupId, var->id, start, count, stride, voidData);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vars (typeconversion): ", status);
        }
      } else {
        if (CCDFNETCDFIO_DEBUG_OPEN) {
          CDBDebug("READ SC: [%s]", var->name.c_str());
        }
        status = nc_get_vara(varGroupId, var->id, start, count, voidData);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vara (typeconversion): ", status);
        }
      }
    } else {
      if (CCDFNETCDFIO_DEBUG_OPEN) {
        CDBDebug("READ: [%s]", var->name.c_str());
      }

      status = nc_get_var(varGroupId, var->id, voidData);
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var (typeconversion): ", status);
      }
    }

    if (status != NC_NOERR) {
      CDBError("Problem with variable %s of type %s (requested %s):", var->name.c_str(), CDF::getCDFDataTypeName(var->currentType).c_str(), CDF::getCDFDataTypeName(type).c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var: ", status);
      return 1;
    }

    if (CCDFNETCDFIO_DEBUG) {
      CDBDebug("Copying %zu elements from type %s to %s", var->getSize(), CDF::getCDFDataTypeName(var->nativeType).c_str(), CDF::getCDFDataTypeName(type).c_str());
    }

    CDFCopyData(var->data, type, voidData, var->nativeType, 0, 0, var->getSize());

    if (CCDFNETCDFIO_DEBUG) {
      CDBDebug("Freeing temporary data object");
    }
    CDF::freeData(&voidData);

    // End of reading data and performing type conversion
  }

  if (type == var->nativeType) {
    if (useStartCount) {
      if (useStriding) {
        if (CCDFNETCDFIO_DEBUG_OPEN) {
          std::string dims = "";
          for (size_t j = 0; j < var->dimensionlinks.size(); j++) {
            if (j > 0) dims += ",";
            CT::printfconcat(dims, "%s[%zu:%zu:%zu]", var->dimensionlinks[j]->name.c_str(), start[j], count[j], start[j]);
          }
          CDBDebug("READ NSCS: [%s](%s)", var->name.c_str(), dims.c_str());
        }
        status = nc_get_vars(varGroupId, var->id, start, count, stride, var->data);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vars (native): ", status);
        }
      } else {
        if (CCDFNETCDFIO_DEBUG_OPEN) {
          std::string dims = "";
          for (size_t j = 0; j < var->dimensionlinks.size(); j++) {
            if (j > 0) dims += ",";
            CT::printfconcat(dims, "%s[%zu:%zu]", var->dimensionlinks[j]->name.c_str(), start[j], count[j]);
          }
          CDBDebug("READ NSC: [%s](%s)", var->name.c_str(), dims.c_str());
        }
        status = nc_get_vara(varGroupId, var->id, start, count, var->data);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_vara (native): ", status);
        }
      }
    } else {
      if (CCDFNETCDFIO_DEBUG_OPEN) {
        CDBDebug("READ N: [%s]", var->name.c_str());
      }
      status = nc_get_var(varGroupId, var->id, var->data);
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var (native): ", status);
      }
    }
    if (status != NC_NOERR) {
      CDBError("Problem with variable %s of type %s (requested %s):", var->name.c_str(), CDF::getCDFDataTypeName(var->currentType).c_str(), CDF::getCDFDataTypeName(type).c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_var: ", status);
      return 1;
    }
    // End of reading data natively.
  }

  if (CCDFNETCDFIO_DEBUG) {
    CDBDebug("Ready.");
  }
  StopWatch_Measure("<CDFNetCDFReader::_readVariableData");
  return 0;
}

int CDFNetCDFReader::readDimensions(int groupId, std::string &groupName) {
  char flatname[NC_MAX_NAME + 1];
  size_t length;
  int nDims;
  status = nc_inq_ndims(groupId, &nDims);

  status = nc_inq_dimids(groupId, &nDims, NULL, 0);

  if (status != NC_NOERR) {
    CDBError("For groupName %s: ", groupName.c_str());
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_dimids: ", status);
    return 1;
  }

  std::vector<int> dimIds(nDims);
  status = nc_inq_dimids(groupId, &nDims, dimIds.data(), 0);
  if (status != NC_NOERR) {
    CDBError("For groupName %s: ", groupName.c_str());
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_dimids: ", status);
    return 1;
  }

  if (status != NC_NOERR) {
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_ndims: ", status);
    return 1;
  }
  for (int j = 0; j < nDims; j++) {
    status = nc_inq_dim(groupId, dimIds[j], flatname, &length);

    if (status != NC_NOERR) {
      CDBError("For groupName %s: ", groupName.c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_dim: ", status);
      return 1;
    }
    std::string name = groupName + flatname;
    try {
      CDF::Dimension *existingDim = cdfObject->getDimensionThrows(name.c_str());
      // Only add non existing variables;
      CDBWarning("Reassigning dim %s", name.c_str());
      if (existingDim->length != length) {
        CDBError("Previously dimensions size for dim %s is not the same as new definition", name.c_str());
        return 1;
      }
    } catch (...) {

      CDF::Dimension *dim = new CDF::Dimension();
      dim->id = dimIds[j];
      dim->setName(name);
      dim->length = length;

      cdfObject->dimensions.push_back(dim);
    }
  }
  return 0;
}

int CDFNetCDFReader::readAttributes(int root_id, std::vector<CDF::Attribute *> &attributes, int varID, int natt) {
  char name[NC_MAX_NAME + 1];
  nc_type type;
  size_t length;
  for (int i = 0; i < natt; i++) {
    status = nc_inq_attname(root_id, varID, i, name);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_attname: ", status);
      return 1;
    }
    // Only add non existing attributes;
    int attributeExists = false;

    for (size_t k = 0; k < attributes.size(); k++) {
      if (attributes[k]->name == name) {
        attributeExists = true;
        break;
      }
    }
    if (attributeExists == false) {
      status = nc_inq_att(root_id, varID, name, &type, &length);
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_att: ", status);
        return 1;
      }
      CDF::Attribute *attr = new CDF::Attribute();
      attr->setName(name);
      attr->type = _typeConversionAtt(type);
      if (attr->type == CDF_UNKNOWN) {
        CDBWarning("Unknown attribute type for attribute %s %d %d %lu", name, type, attr->type, attr->length);
      }
      attr->length = length;
      CDF::allocateData(attr->getType(), &attr->data, attr->length + 1);
      if (type != NC_STRING) {
        status = nc_get_att(root_id, varID, name, attr->data);
        if (type == NC_CHAR) ((char *)attr->data)[attr->length] = '\0';
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_att: ", status);
          return 1;
        }
      } else {
        status = nc_get_att_string(root_id, varID, name, (char **)attr->data);
        if (status != NC_NOERR) {
          CDBError("[%s]: %s %d", nc_strerror(status), "nc_get_att: ", status);
          return 1;
        }
      }
      attributes.push_back(attr);
    }
  }
  return 0;
}

int CDFNetCDFReader::_findNCGroupIdForCDFVariable(const std::string &varName) {
  auto paths = CT::split(varName, CDFNetCDFGroupSeparator);
  if (paths.size() <= 1) {
    return root_id;
  }
  int currentId = root_id;
  for (size_t j = 0; j < paths.size() - 1; j++) {
    int grp_ncid;
    status = nc_inq_ncid(currentId, paths[j].c_str(), &grp_ncid);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_ncid: ", status);
      return -1;
    }
    currentId = grp_ncid;
  }
  return currentId;
};

int CDFNetCDFReader::readVariables(int groupId, std::string &groupName, int mode) {
  int nGroups;
  status = nc_inq_grps(groupId, &nGroups, NULL);
  if (status != NC_NOERR) {
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_grpname_full: ", status);
    return 1;
  }

  if (nGroups > 0) {
    int *groupIds = new int[nGroups];
    status = nc_inq_grps(groupId, NULL, groupIds);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_grps: ", status);
      delete[] groupIds;
      return 1;
    }

    for (int g = 0; g < nGroups; g++) {
      char foundGroupName[NC_MAX_NAME + 1];
      status = nc_inq_grpname(groupIds[g], foundGroupName);
      if (status != NC_NOERR) {
        CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_grpname: ", status);
        delete[] groupIds;
        return 1;
      }
      std::string newGroupName;
      if (groupName.length() > 0) {
        newGroupName = CT::printf("%s%s%s", groupName.c_str(), foundGroupName, CDFNetCDFGroupSeparator);
      } else {
        newGroupName = CT::printf("%s%s", foundGroupName, CDFNetCDFGroupSeparator);
      }
      status = readVariables(groupIds[g], newGroupName, mode);
      if (status != 0) {
        CDBError("readVariables failed for group [%s]", newGroupName.c_str());
        delete[] groupIds;
        return 1;
      }
    }

    delete[] groupIds;
  }
  if (CCDFNETCDFWRITER_DEBUG) {
    CDBDebug("Start reading group [%s] with id [%d]", groupName.c_str(), groupId);
  }

  if (mode == 0) {
    status = readDimensions(groupId, groupName);
    if (status != 0) return 1;
    if (status != 0) {
      CDBError("readDimensions failed for group [%s]", groupName.c_str());
      return 1;
    }
    StopWatch_Measure("readDim");
    return 0;
  }

  char flatname[NC_MAX_NAME + 1];
  nc_type type;
  int ndims;
  int natt;
  int dimids[NC_MAX_VAR_DIMS];
  bool isDimension;
  int nVars;
  status = nc_inq_nvars(groupId, &nVars);
  if (status != NC_NOERR) {
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_nvars: ", status);
    return 1;
  }
  for (int j = 0; j < nVars; j++) {
    status = nc_inq_var(groupId, j, flatname, &type, &ndims, dimids, &natt);
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq_var: ", status);
      return 1;
    }

    std::string name = groupName + flatname;

    // Only add non existing variables...
    try {
      cdfObject->getVariableThrows(name.c_str());
    } catch (...) {
      CDF::Variable *var = new CDF::Variable();
      cdfObject->variables.push_back(var);
      isDimension = false;
      // Is this a dimension:
      for (size_t i = 0; i < cdfObject->dimensions.size(); i++) {
        if (cdfObject->dimensions[i]->name == name) {
          isDimension = true;
          break;
        }
      }
      // Dimension links:

      for (int k = 0; k < ndims; k++) {
        bool foundDim = false;
        for (size_t i = 0; i < cdfObject->dimensions.size(); i++) {
          if (cdfObject->dimensions[i]->id == dimids[k]) {
            var->dimensionlinks.push_back(cdfObject->dimensions[i]);
            foundDim = true;
            break;
          }
        }
        if (foundDim == false) {
          CDBError("For variable [%s] unable to find dimensionwith id %d: Nr of needed dims: %d, numdims found in "
                   "cdfobject: %lu",
                   name.c_str(), dimids[k], ndims, cdfObject->dimensions.size());
          for (size_t j = 0; j < cdfObject->dimensions.size(); j++) {
            CDBDebug("%lu: %s with id %d", j, cdfObject->dimensions[j]->name.c_str(), cdfObject->dimensions[j]->id);
          }
          return 1;
        }
      }

      // Attributes:
      status = readAttributes(groupId, var->attributes, j, natt);
      if (status != 0) return 1;

      // Check for signed/unsigned status via opendap
      bool varIsUnsigned = false;
      CDF::Attribute *_Unsigned = var->getAttributeNE("_Unsigned");
      if (_Unsigned != NULL) {
        if (_Unsigned->toString() == "true") {
          varIsUnsigned = true;
        }
      }

      // Variable type
      nc_type thisType = _typeConversionVar(type, varIsUnsigned);

      if (varIsUnsigned) {
        CDF::Attribute *FillValue = var->getAttributeNE("_FillValue");
        if (FillValue != NULL) {
          FillValue->type = thisType;
        }
      }

      if (thisType == CDF_CHAR && var->dimensionlinks.size() == 2) {
        // Read a fixed-length char array char(numStrings, stringLength) as a 1D string variable. This is how a string
        // valued coordinate variable is stored in NetCDF classic files, e.g. char risk_profile(risk_profile, string16) by xarray.
        bool isStringCoordinateVariable = isDimension && var->dimensionlinks[0]->name == name;
        if (var->dimensionlinks[1]->name == "maxStrlen64" || isStringCoordinateVariable) {
          var->dimensionlinks.pop_back();
          thisType = CDF_STRING;
          var->isString(true);
        }
      }

      var->setType(thisType);
      var->nativeType = thisType;
      var->setName(name);
      var->id = j;
      var->setParentCDFObject(cdfObject);
      var->isDimension = isDimension;

      // It is essential that the variable knows which reader can be used to read the data
      var->setCDFReaderPointer((void *)this);
    }
  }
  return 0;
}

CDFType CDFNetCDFReader::_typeConversionAtt(nc_type type) {
  if (type == NC_BYTE) return CDF_BYTE;
  if (type == NC_UBYTE) return CDF_UBYTE;
  if (type == NC_CHAR) return CDF_CHAR;
  if (type == NC_SHORT) return CDF_SHORT;
  if (type == NC_USHORT) return CDF_USHORT;
  if (type == NC_INT) return CDF_INT;
  if (type == NC_UINT) return CDF_UINT;
  if (type == NC_INT64) return CDF_INT64;
  if (type == NC_UINT64) return CDF_UINT64;
  if (type == NC_FLOAT) return CDF_FLOAT;
  if (type == NC_DOUBLE) return CDF_DOUBLE;
  if (type == NC_STRING) return CDF_STRING;
  CDBWarning("Warning unknown attribute type %d", type);
  return CDF_UNKNOWN;
}

CDFType CDFNetCDFReader::_typeConversionVar(nc_type type, bool isUnsigned) {
  if (isUnsigned) {
    if (type == NC_BYTE) return CDF_UBYTE;
    if (type == NC_UBYTE) return CDF_UBYTE;
    if (type == NC_CHAR) return CDF_UBYTE;
    if (type == NC_SHORT) return CDF_USHORT;
    if (type == NC_USHORT) return CDF_USHORT;
    if (type == NC_INT) return CDF_UINT;
    if (type == NC_UINT) return CDF_UINT;
    if (type == NC_INT64) return CDF_UINT64;
    if (type == NC_UINT64) return CDF_UINT64;
  } else {
    if (type == NC_BYTE) return CDF_BYTE;
    if (type == NC_UBYTE) return CDF_UBYTE;
    if (type == NC_CHAR) return CDF_CHAR;
    if (type == NC_SHORT) return CDF_SHORT;
    if (type == NC_USHORT) return CDF_USHORT;
    if (type == NC_INT) return CDF_INT;
    if (type == NC_UINT) return CDF_UINT;
    if (type == NC_INT64) return CDF_INT64;
    if (type == NC_UINT64) return CDF_UINT64;
  }
  if (type == NC_FLOAT) return CDF_FLOAT;
  if (type == NC_DOUBLE) return CDF_DOUBLE;
  if (type == NC_STRING) return CDF_STRING;

  return CDF_UNKNOWN;
}

int CDFNetCDFReader::open(const char *fileName) {

  if (cdfObject == NULL) {
    CDBError("No CDFObject defined, use CDFObject::attachCDFReader(CDFNetCDFReader*). Please note that this function "
             "should be called by CDFObject open routines.");
    return 1;
  }
  this->fileName = fileName;

  // Check type sizes
  if (sizeof(char) != 1) {
    CDBError("The size of char is unequeal to 8 Bits");
    return 1;
  }
  if (sizeof(short) != 2) {
    CDBError("The size of short is unequeal to 16 Bits");
    return 1;
  }
  if (sizeof(int) != 4) {
    CDBError("The size of int is unequeal to 32 Bits");
    return 1;
  }
  if (sizeof(float) != 4) {
    CDBError("The size of float is unequeal to 32 Bits");
    return 1;
  }
  if (sizeof(double) != 8) {
    CDBError("The size of double is unequeal to 64 Bits");
    return 1;
  }

  if (CCDFNETCDFIO_DEBUG_OPEN) {
    CDBDebug("NC_OPEN opening %s", fileName);
  }

  _setChunkReadCache();
  traceTimingsSpanStart(TraceTimingType::FSNCOPEN);
  status = nc_open(fileName, NC_NOWRITE, &root_id);
  traceTimingsSpanEnd(TraceTimingType::FSNCOPEN);
  if (status != NC_NOERR) {
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_open: ", status);
    return 1;
  }

  StopWatch_Measure("CDFNetCDFReader open file\n");
  int nDims, nVars, nRootAttributes, unlimDimIdP;
  status = nc_inq(root_id, &nDims, &nVars, &nRootAttributes, &unlimDimIdP);
  if (status != NC_NOERR) {
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_inq: ", status);
    return 1;
  }
  StopWatch_Measure("NC_INQ");

  // First readdims
  std::string groupName = "";
  traceTimingsSpanStart(TraceTimingType::FSNCREADDIMS);
  status = readVariables(root_id, groupName, 0);
  traceTimingsSpanEnd(TraceTimingType::FSNCREADDIMS);
  if (status != 0) return 1;

  // Second read vars
  groupName = "";
  traceTimingsSpanStart(TraceTimingType::FSNCREADVARS);
  status = readVariables(root_id, groupName, 1);
  traceTimingsSpanEnd(TraceTimingType::FSNCREADVARS);
  if (status != 0) return 1;

  StopWatch_Measure("readVar");

  traceTimingsSpanStart(TraceTimingType::FSNCREADATTRS);
  status = readAttributes(root_id, cdfObject->attributes, NC_GLOBAL, nRootAttributes);
  traceTimingsSpanEnd(TraceTimingType::FSNCREADATTRS);
  if (status != 0) return 1;
  StopWatch_Measure("readAttr");
  return 0;
}

int CDFNetCDFReader::close() {
  if (root_id != -1) {
    if (CCDFNETCDFIO_DEBUG) {
      CDBDebug("CLOSING %s", fileName.c_str());
    }
    nc_close(root_id);
  }
  root_id = -1;
  return 0;
}

/********************************* NetCDFWriter class *****************************************************************/

nc_type CDFNetCDFWriter::NCtypeConversion(CDFType type) {
  if (type == CDF_BYTE) return NC_BYTE;
  if (type == CDF_UBYTE) return NC_UBYTE;
  if (type == CDF_CHAR) return NC_CHAR;
  if (type == CDF_SHORT) return NC_SHORT;
  if (type == CDF_USHORT) return NC_USHORT;
  if (type == CDF_INT) return NC_INT;
  if (type == CDF_UINT) return NC_UINT;
  if (type == CDF_INT64) return NC_INT64;
  if (type == CDF_UINT64) return NC_UINT64;
  if (type == CDF_FLOAT) return NC_FLOAT;
  if (type == CDF_DOUBLE) return NC_DOUBLE;
  if (type == CDF_STRING) return NC_STRING;
  return NC_DOUBLE;
}

std::string CDFNetCDFWriter::NCtypeConversionToString(CDFType type) {
  std::string r = "NC_DOUBLE";
  if (type == CDF_BYTE) r = "NC_BYTE";
  if (type == CDF_UBYTE) r = "NC_UBYTE";
  if (type == CDF_CHAR) r = "NC_CHAR";
  if (type == CDF_SHORT) r = "NC_SHORT";
  if (type == CDF_USHORT) r = "NC_USHORT";
  if (type == CDF_INT) r = "NC_INT";
  if (type == CDF_UINT) r = "NC_UINT";
  if (type == CDF_INT64) r = "NC_INT64";
  if (type == CDF_UINT64) r = "NC_UINT64";
  if (type == CDF_FLOAT) r = "NC_FLOAT";
  if (type == CDF_DOUBLE) r = "NC_DOUBLE";
  if (type == CDF_STRING) r = "NC_STRING";
  if (type == CDF_UNKNOWN) r = "NC_DOUBLE";
  return r;
}

CDFNetCDFWriter::CDFNetCDFWriter(CDFObject *cdfObject) {
  this->cdfObject = cdfObject;
  writeData = true;
  readData = true;
  listNCCommands = false;
  netcdfMode = 4;
  shuffle = 0;
  deflate = 1;
  deflate_level = 2;
};

CDFNetCDFWriter::~CDFNetCDFWriter() {
  for (size_t j = 0; j < dimensions.size(); j++) {
    delete dimensions[j];
  }
};

void CDFNetCDFWriter::setDeflateShuffle(int deflate, int deflate_level, int shuffle) {
  this->deflate = deflate;
  this->shuffle = shuffle;
  this->deflate_level = deflate_level;
}

void CDFNetCDFWriter::setNetCDFMode(int mode) {
  if (mode != 3 && mode != 4) {
    CDBError("Illegal netcdf mode %d: keeping mode %d", mode, netcdfMode);
    return;
  }
  netcdfMode = mode;
};

void CDFNetCDFWriter::disableVariableWrite() { writeData = false; };

void CDFNetCDFWriter::disableReadData() { readData = false; };

void CDFNetCDFWriter::recordNCCommands(bool enable) { listNCCommands = enable; }

std::string CDFNetCDFWriter::getNCCommands() { return NCCommands; };

int CDFNetCDFWriter::write(const char *fileName) { return write(fileName, NULL); }

int CDFNetCDFWriter::write(const char *fileName, void (*progress)(const char *message, float percentage)) {
  NCCommands = "";
  if (listNCCommands) {
    CT::printfconcat(NCCommands, "int root_id;\n");
    CT::printfconcat(NCCommands, "size_t start[];\n");
    CT::printfconcat(NCCommands, "size_t count[];\n");
    CT::printfconcat(NCCommands, "int dimIDArray[];\n");
    CT::printfconcat(NCCommands, "int shuffle=%d;\n", shuffle);
    CT::printfconcat(NCCommands, "int deflate=%d;\n", deflate);
    CT::printfconcat(NCCommands, "int deflate_level=%d;\n", deflate_level);
    CT::printfconcat(NCCommands, "int numDims=%d;\n", 0);
    CT::printfconcat(NCCommands, "void *variable_data=NULL;\n");

    for (size_t j = 0; j < cdfObject->dimensions.size(); j++) {
      CT::printfconcat(NCCommands, "int dim_id_%zu;\n", j);
    }
    for (size_t j = 0; j < cdfObject->variables.size(); j++) {
      CT::printfconcat(NCCommands, "int var_id_%zu;\n", j);
    }
  }

  this->fileName = fileName;
  if (CCDFNETCDFWRITER_DEBUG) {
    CDBDebug("Writing to file %s", fileName);
  }
  if (netcdfMode > 3) {
    status = nc_create(fileName, NC_NETCDF4 | NC_CLOBBER, &root_id);
    if (listNCCommands) {
      CT::printfconcat(NCCommands, "nc_create(\"%s\" ,NC_NETCDF4|NC_CLOBBER , &root_id);\n", fileName);
    }
  } else {
    status = nc_create(fileName, NC_CLOBBER | NC_64BIT_OFFSET, &root_id);
    if (listNCCommands) {
      CT::printfconcat(NCCommands, "nc_create(\"%s\" ,NC_CLOBBER|NC_64BIT_OFFSET , &root_id);\n", fileName);
    }
  }
  if (status != NC_NOERR) {
    CDBError("Unable to create %s", fileName);
    CDBError("[%s]: %s %d", nc_strerror(status), "nc_create: ", status);
    nc_close(root_id);
    root_id = -1;

    return 1;
  }
  status = _write(progress);
  if (CCDFNETCDFWRITER_DEBUG) {
    CDBDebug("Finished writing to file %s", fileName);
  }

  nc_close(root_id);
  root_id = -1;
  if (listNCCommands) {
    CT::printfconcat(NCCommands, "nc_close(root_id);\n");
  }

  return status;
};

int CDFNetCDFWriter::_write(void (*progress)(const char *message, float percentage)) {
  if (CCDFNETCDFWRITER_DEBUG) {
    CDBDebug("Writing global attributes");
  }

  // Write global attributes
  for (size_t i = 0; i < cdfObject->attributes.size(); i++) {
    status =
        nc_put_att(root_id, NC_GLOBAL, cdfObject->attributes[i]->name.c_str(), NCtypeConversion(cdfObject->attributes[i]->getType()), cdfObject->attributes[i]->length, cdfObject->attributes[i]->data);
    if (listNCCommands) {

      void *data = cdfObject->attributes[i]->data;
      size_t length = cdfObject->attributes[i]->length;
      CDFType type = cdfObject->attributes[i]->getType();
      if (type == CDF_CHAR || type == CDF_UBYTE || type == CDF_BYTE) {
        std::string out = "";
        out.append((const char *)data, length);
        CT::printfconcat(NCCommands, "nc_put_att(root_id, NC_GLOBAL, \"%s\",%s,%zu,\"%s\");\n", cdfObject->attributes[i]->name.c_str(), NCtypeConversionToString(type).c_str(),
                         cdfObject->attributes[i]->length, out.c_str());
      } else {
        if (type == CDF_INT || type == CDF_UINT) {
          CT::printfconcat(NCCommands, "int attrData_%zu[]={", i);
          for (size_t n = 0; n < length; n++) {
            CT::printfconcat(NCCommands, "%d", ((int *)data)[n]);
            if (n < length - 1) {
              CT::printfconcat(NCCommands, ",");
            }
            CT::printfconcat(NCCommands, "};\n");
          }
        }

        if (type == CDF_INT64 || type == CDF_UINT64) {
          CT::printfconcat(NCCommands, "int64 attrData_%zu[]={", i);
          for (size_t n = 0; n < length; n++) {
            CT::printfconcat(NCCommands, "%ld", ((long *)data)[n]);
            if (n < length - 1) {
              CT::printfconcat(NCCommands, ",");
            }
            CT::printfconcat(NCCommands, "};\n");
          }
        }

        if (type == CDF_SHORT || type == CDF_USHORT) {
          CT::printfconcat(NCCommands, "short attrData_%zu[]={", i);
          for (size_t n = 0; n < length; n++) {
            CT::printfconcat(NCCommands, "%d", ((short *)data)[n]);
            if (n < length - 1) {
              CT::printfconcat(NCCommands, ",");
            }
            CT::printfconcat(NCCommands, "};\n");
          }
        }

        if (type == CDF_FLOAT) {
          CT::printfconcat(NCCommands, "float attrData_%zu[]={", i);
          for (size_t n = 0; n < length; n++) {
            CT::printfconcat(NCCommands, "%f", ((float *)data)[n]);
            if (n < length - 1) {
              CT::printfconcat(NCCommands, ",");
            }
            CT::printfconcat(NCCommands, "};\n");
          }
        }

        if (type == CDF_DOUBLE) {
          CT::printfconcat(NCCommands, "float attrData_%zu[]={", i);
          for (size_t n = 0; n < length; n++) {
            CT::printfconcat(NCCommands, "%f", ((double *)data)[n]);
            if (n < length - 1) {
              CT::printfconcat(NCCommands, ",");
            }
            CT::printfconcat(NCCommands, "};\n");
          }
        }
        CT::printfconcat(NCCommands, "nc_put_att(root_id, NC_GLOBAL, \"%s\",%s,%zu,attrData_%zu);\n", cdfObject->attributes[i]->name.c_str(), NCtypeConversionToString(type).c_str(),
                         cdfObject->attributes[i]->length, i);
      }
    }

    if (status != NC_NOERR) {
      CDBError("For attribute NC_GLOBAL::%s of type %s:", cdfObject->attributes[i]->name.c_str(), CDF::getCDFDataTypeName(cdfObject->attributes[i]->getType()).c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_put_att: ", status);
      return 1;
    }
  }
  if (CCDFNETCDFWRITER_DEBUG) {
    CDBDebug("Define dimensions");
  }

  // Define dimensions
  for (size_t j = 0; j < cdfObject->dimensions.size(); j++) {
    CDF::Dimension *dim = new CDF::Dimension();
    dim->setName(cdfObject->dimensions[j]->name);
    dim->length = cdfObject->dimensions[j]->length;

    status = nc_def_dim(root_id, dim->name.c_str(), dim->length, &dim->id);
    if (CCDFNETCDFWRITER_DEBUG) {
      CDBDebug("DEF DIM %s %zu %d", dim->name.c_str(), dim->length, dim->id);
    }
    if (listNCCommands) {
      CT::printfconcat(NCCommands, "nc_def_dim(root_id,\"%s\" , %zu, &dim_id_%zu);\n", dim->name.c_str(), dim->length, j);
    }
    if (status != NC_NOERR) {
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_def_dim: ", status);
      delete dim;
      return 1;
    }
    dimensions.push_back(dim);
  }

  int nrVarsWritten = 0;
  // Write the variables
  // First write the variables connected to dimensions and later the variables itself
  // writeDimsFirst==0: dimension variables
  // writeDimsFirst==1: variables
  for (int writeDimsFirst = 0; writeDimsFirst < 2; writeDimsFirst++) {
    if (CCDFNETCDFWRITER_DEBUG) {
      if (writeDimsFirst == 0) {
        CDBDebug("Write dimensions");
      }
      if (writeDimsFirst == 1) {
        CDBDebug("Write variables");
      }
    }

    // Write all different variables.
    for (size_t j = 0; j < cdfObject->variables.size(); j++) {
      // Get the variable names with these dimensions
      CDF::Variable *variable = cdfObject->variables[j];
      const char *name = variable->name.c_str();
      if (CCDFNETCDFWRITER_DEBUG) {
        if (writeDimsFirst == 0) {
          CDBDebug("Writing %s", name);
        }
      }

      int numDims = variable->dimensionlinks.size();
      if ((variable->isDimension == true && writeDimsFirst == 0) || (variable->isDimension == false && writeDimsFirst == 1)) {
        {
          std::vector<int> dimIDS(numDims);
          std::vector<int> NCCommandID(numDims);

          size_t totalVariableSize = 0;
          // Find dim and chunk info
          std::string variableInfo(name);
          variableInfo += "\t(";
          for (int i = 0; i < numDims; i++) {
            for (size_t k = 0; k < dimensions.size(); k++) {
              if (dimensions[k]->name == variable->dimensionlinks[i]->name) {
                dimIDS[i] = dimensions[k]->id;
                NCCommandID[i] = k;
                if (totalVariableSize == 0) totalVariableSize = 1;
                totalVariableSize *= dimensions[k]->length;
                CT::printfconcat(variableInfo, "%s=%zu", dimensions[k]->name.c_str(), dimensions[k]->length);
                if (i + 1 < numDims) variableInfo += ",";
              }
            }
          }
          variableInfo += ")";
          int nc_var_id;
          status = nc_redef(root_id);
          if (listNCCommands) {
            CT::printfconcat(NCCommands, "nc_redef(root_id);\n");
          }
          status = nc_def_var(root_id, name, NCtypeConversion(variable->currentType), numDims, dimIDS.data(), &nc_var_id);
          if (status != NC_NOERR) {
            CDBError("Unable to define variable %s", name);
            CDBError("[%s]: %s %d", nc_strerror(status), "nc_def_var: ", status);
            return 1;
          }
          if (listNCCommands) {

            CT::printfconcat(NCCommands, "numDims=%d;\n", numDims);
            for (int k = 0; k < numDims; k++) {
              CT::printfconcat(NCCommands, "dimIDArray[%d]=dim_id_%d;\n", k, NCCommandID[k]);
            }
            CT::printfconcat(NCCommands, "nc_def_var(root_id, \"%s\",%s,numDims, dimIDArray,&var_id_%zu);\n", name, NCtypeConversionToString(variable->currentType).c_str(), j);
          }

          // Set chunking and deflate options

          if (netcdfMode >= 4 && numDims > 0 && 1 == 1) {

            std::vector<size_t> chunkSizes(variable->dimensionlinks.size());

            if (variable->dimensionlinks.size() > 2) {

              for (size_t m = 0; m < variable->dimensionlinks.size(); m++) {
                chunkSizes[m] = variable->dimensionlinks[m]->getSize();
                try {
                  std::string standardName = cdfObject->getVariableThrows(variable->dimensionlinks[m]->name.c_str())->getAttributeThrows("standard_name")->toString();
                  if (standardName == "time") {
                    chunkSizes[m] = 1;
                  }
                } catch (int e) {
                }
              }

              status = nc_def_var_chunking(root_id, nc_var_id, 0, chunkSizes.data());
              if (status != NC_NOERR) {
                CDBError("[%s]: %s %d", nc_strerror(status), "nc_def_var_chunking: ", status);
                return 1;
              }
            }
          }

          if (netcdfMode >= 4) {
            /* Only set deflate settings on non-scalar variables */
            /* Compression on variable length variables is no longer supported: https://github.com/Unidata/netcdf-c/pull/2231 */
            if (variable->dimensionlinks.size() > 0 && variable->currentType != CDF_STRING) {
              status = nc_def_var_deflate(root_id, nc_var_id, shuffle, deflate, deflate_level);
              if (status != NC_NOERR) {
                CDBError("[%s]: %s %d", nc_strerror(status), "nc_def_var_deflate: ", status);
                return 1;
              }
              if (listNCCommands) {
                CT::printfconcat(NCCommands, "nc_def_var_deflate(root_id,var_id_%zu,shuffle ,deflate, deflate_level);\n", j);
              }
            }
          }

          // copy data
          if (CCDFNETCDFWRITER_DEBUG) {
            std::string message;
            message = CT::printf("%d/%zu Copying data for variable %s: total %d bytes", nrVarsWritten + 1, cdfObject->variables.size(), variableInfo.c_str(),
                                 int(totalVariableSize) * CDF::getTypeSize(variable->getType()));
            CDBDebug("%s", message.c_str());
          }
          // Copy attributes for this specific variable
          for (size_t i = 0; i < variable->attributes.size(); i++) {
            if (variable->attributes[i]->name != "CLASS" && variable->attributes[i]->name != "_Netcdf4Dimid") {
              nc_type type = NCtypeConversion(variable->attributes[i]->getType());
              if (variable->attributes[i]->name == "_FillValue") {
                type = variable->getType();
              }
              status = nc_put_att(root_id, nc_var_id, variable->attributes[i]->name.c_str(), type, variable->attributes[i]->length, variable->attributes[i]->data);
              if (listNCCommands) {

                void *data = variable->attributes[i]->data;
                size_t length = variable->attributes[i]->length;
                if (type == CDF_CHAR || type == CDF_UBYTE || type == CDF_BYTE) {
                  std::string out = "";
                  out.append((const char *)data, length);
                  CT::printfconcat(NCCommands, "nc_put_att(root_id, var_id_%zu, \"%s\",%s,%zu,\"%s\");\n", j, variable->attributes[i]->name.c_str(), NCtypeConversionToString(type).c_str(),
                                   variable->attributes[i]->length, out.c_str());
                } else {
                  if (type == CDF_INT || type == CDF_UINT) {
                    CT::printfconcat(NCCommands, "int attrData_%zu_%zu[]={", j, i);
                    for (size_t n = 0; n < length; n++) {
                      CT::printfconcat(NCCommands, "%d", ((int *)data)[n]);
                      if (n < length - 1) {
                        CT::printfconcat(NCCommands, ",");
                      }
                      CT::printfconcat(NCCommands, "};\n");
                    }
                  }

                  if (type == CDF_INT64 || type == CDF_UINT64) {
                    CT::printfconcat(NCCommands, "int attrData_%zu_%zu[]={", j, i);
                    for (size_t n = 0; n < length; n++) {
                      CT::printfconcat(NCCommands, "%ld", ((long *)data)[n]);
                      if (n < length - 1) {
                        CT::printfconcat(NCCommands, ",");
                      }
                      CT::printfconcat(NCCommands, "};\n");
                    }
                  }

                  if (type == CDF_SHORT || type == CDF_USHORT) {
                    CT::printfconcat(NCCommands, "short attrData_%zu_%zu[]={", j, i);
                    for (size_t n = 0; n < length; n++) {
                      CT::printfconcat(NCCommands, "%d", ((short *)data)[n]);
                      if (n < length - 1) {
                        CT::printfconcat(NCCommands, ",");
                      }
                      CT::printfconcat(NCCommands, "};\n");
                    }
                  }

                  if (type == CDF_FLOAT) {
                    CT::printfconcat(NCCommands, "float attrData_%zu_%zu[]={", j, i);
                    for (size_t n = 0; n < length; n++) {
                      CT::printfconcat(NCCommands, "%f", ((float *)data)[n]);
                      if (n < length - 1) {
                        CT::printfconcat(NCCommands, ",");
                      }
                      CT::printfconcat(NCCommands, "};\n");
                    }
                  }

                  if (type == CDF_DOUBLE) {
                    CT::printfconcat(NCCommands, "double attrData_%zu_%zu[]={", j, i);
                    for (size_t n = 0; n < length; n++) {
                      CT::printfconcat(NCCommands, "%f", ((double *)data)[n]);
                      if (n < length - 1) {
                        CT::printfconcat(NCCommands, ",");
                      }
                      CT::printfconcat(NCCommands, "};\n");
                    }
                  }
                  CT::printfconcat(NCCommands, "nc_put_att(root_id, var_id_%zu, \"%s\",%s,%zu,attrData_%zu_%zu);\n", j, variable->attributes[i]->name.c_str(), NCtypeConversionToString(type).c_str(),
                                   variable->attributes[i]->length, j, i);
                }
              }

              if (status != NC_NOERR) {
                CDBError("Trying to write attribute %s with type %s for variable %s with type %s\nnc_put_att: %s", variable->attributes[i]->name.c_str(),
                         CDF::getCDFDataTypeName(variable->attributes[i]->getType()).c_str(), variable->name.c_str(), CDF::getCDFDataTypeName(variable->currentType).c_str(), nc_strerror(status));
                return 1;
              }
            }
          }
          if ((numDims > 0 && writeData == true)) {
            bool needsDimIteration = false;
            int iterativeDimIndex = variable->getIterativeDimIndex();
            if (iterativeDimIndex != -1) needsDimIteration = true;
            if (variable->isDimension) needsDimIteration = false;
            std::vector<size_t> start(variable->dimensionlinks.size()), count(variable->dimensionlinks.size());
            for (size_t j = 0; j < variable->dimensionlinks.size(); j++) {
              start[j] = 0;
              count[j] = variable->dimensionlinks[j]->getSize();
            }
            status = nc_enddef(root_id);
            if (status != NC_NOERR) {
              CDBError("For variable %s:", variable->name.c_str());
              CDBError("[%s]: %s %d", nc_strerror(status), "nc_enddef: ", status);
              return 1;
            }
            if (listNCCommands) {
              CT::printfconcat(NCCommands, "nc_enddef(root_id);\n");
            }

            if (CCDFNETCDFWRITER_DEBUG) {
              CDBDebug("--- Copying Variable %s. needsDimIteration = %d---", variable->name.c_str(), needsDimIteration);
            }
            if (needsDimIteration == false) {
              int status = copyVar(variable, nc_var_id, start.data(), count.data());
              if (status != 0) return status;
            } else {

              for (size_t id = 0; id < variable->dimensionlinks[iterativeDimIndex]->getSize(); id++) {

                std::string progressMessage;
                progressMessage = CT::printf("\"%d/%zu iterating dim %s with index %zu/%zu for variable %s\"", nrVarsWritten + 1, cdfObject->variables.size(),
                                             variable->dimensionlinks[iterativeDimIndex]->name.c_str(), id, variable->dimensionlinks[iterativeDimIndex]->getSize(), variable->name.c_str());

                float varPercentage = float(nrVarsWritten) / float(cdfObject->variables.size());
                float dimPercentage = (float(id) / float(variable->dimensionlinks[iterativeDimIndex]->getSize())) / float(cdfObject->variables.size());
                float percentage = (varPercentage + dimPercentage) * 100;

                if (CCDFNETCDFWRITER_DEBUG) {
                  CDBDebug("%s", progressMessage.c_str());
                }
                (*progress)(progressMessage.c_str(), percentage);
                start[iterativeDimIndex] = id;
                count[iterativeDimIndex] = 1;

                int status = copyVar(variable, nc_var_id, start.data(), count.data());

                if (status != 0) return status;
              }
            }
            nc_sync(root_id);
            if (listNCCommands) {
              CT::printfconcat(NCCommands, "nc_sync(root_id);\n");
            }
          }

          nrVarsWritten++;
        }
      }
    }
  }
  return 0;
};

int CDFNetCDFWriter::copyVar(CDF::Variable *variable, int nc_var_id, size_t *start, size_t *count) {
  std::vector<ptrdiff_t> stride(variable->dimensionlinks.size(), 1);

  if (readData == true) {

    // TODO should read iterative for iterative dims.

    status = variable->readData(variable->currentType, start, count, stride.data());
    if (status != 0) {
      CDBError("Reading of variable %s failed", variable->name.c_str());
      return 1;
    }
    if (variable->data == NULL) {
      CDBError("variable->data == NULL for variable %s", variable->name.c_str());
      return 1;
    }
    if (CCDFNETCDFWRITER_DEBUG) {
      CDBDebug("Variable %s read", variable->name.c_str());
    }

    // Apply longitude warping of the data
    // EG 0-360 to -180 till -180
  }
  if (status == 0) {
    if (variable->data == NULL) {
      CDBError("variable->data==NULL for %s", variable->name.c_str());
      return 1;
    }
    if (CCDFNETCDFWRITER_DEBUG) {
      for (size_t i = 0; i < variable->dimensionlinks.size(); i++) {
        CDBDebug("Writing %s,%zu: %zu %zu\t\t[%zu]", variable->name.c_str(), i, start[i], count[i], variable->getSize());
      }
    }

    status = nc_put_vara(root_id, nc_var_id, start, count, variable->data);
    if (listNCCommands) {
      CT::printfconcat(NCCommands, "//");
      for (size_t j = 0; j < variable->dimensionlinks.size(); j++) {
        CT::printfconcat(NCCommands, "%s\t", variable->dimensionlinks[j]->name.c_str());
      }
      CT::printfconcat(NCCommands, "\n");
      for (size_t j = 0; j < variable->dimensionlinks.size(); j++) {
        CT::printfconcat(NCCommands, "start[%zu]=%zu;\t", j, start[j]);
      }
      CT::printfconcat(NCCommands, "\n");
      for (size_t j = 0; j < variable->dimensionlinks.size(); j++) {
        CT::printfconcat(NCCommands, "count[%zu]=%zu;\t", j, count[j]);
      }
      CT::printfconcat(NCCommands, "\n");
      CT::printfconcat(NCCommands, "//variable_data should be defined here\n");
      CT::printfconcat(NCCommands, "//nc_put_vara(root_id,var_id_%d,start,count,variable_data);\n", nc_var_id);
    }
    if (status != NC_NOERR) {
      CDBError("For variable %s:", variable->name.c_str());
      CDBError("[%s]: %s %d", nc_strerror(status), "nc_put_var: ", status);
      return 1;
    }
  }
  // Free the variable data
  if (readData == true) {
    if (CCDFNETCDFWRITER_DEBUG) {
      CDBDebug("Free variable %s", variable->name.c_str());
    }
    if (!variable->isDimension) variable->freeData();
  }
  return 0;
};
