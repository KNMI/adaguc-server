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

#include "CDFObjectStore.h"
#include "CDebugger.h"
#include "CCDFNetCDFIO.h"
#include "CCDFHDF5IO.h"
#include "CCDFGeoJSONIO.h"
#include "CCDFPNGIO.h"

#include <algorithm>
#include "CConvertASCAT.h"
#include "CConvertUGRIDMesh.h"
#include "CConvertADAGUCVector.h"
#include "CConvertADAGUCPoint.h"
#include "CConvertKNMIH5EchoToppen.h"
#include "CConvertCurvilinear.h"
#include "CConvertH5VolScan.h"
#include "CConvertHexagon.h"
#include "CConvertGeoJSON.h"
#include "CConvertEProfile.h"
#include "CConvertTROPOMI.h"
#include "CConvertLatLonGrid.h"
#include "CConvertLatLonBnds.h"
#include "CCDFCSVReader.h"
#include "CCDFKerchunkIO.h"
#include "CCDFReader.h"
#include "CDataSource.h"
#include "CTString.h"
static const bool CDFOBJECTSTORE_DEBUG = false;
#define MAX_OPEN_FILES 500

CDFObjectStore *_cdfObjectStore = nullptr;
bool EXTRACT_HDF_NC_VERBOSE = false;

/**
 * True when the layer reads the image grids of KNMI HDF5 lightning (LGT) files instead of the lightning events, configured with
 * <DataReader mode="grid">HDF5</DataReader>
 */
static bool readsKNMIHDF5LightningGrid(CDataSource *dataSource) {
  if (dataSource == NULL || dataSource->cfgLayer == NULL || dataSource->cfgLayer->DataReader.empty()) return false;
  const auto &dataReader = dataSource->cfgLayer->DataReader[0];
  return dataReader.elementValue == "HDF5" && CT::equalsIgnoreCase(dataReader.attr.mode, "grid");
}

/**
 * Get a CDFReader based on information in the datasource. In the Layer element this can be configured with <DataReader>HDF5</DataReader>
 * @param dataSource The configured datasource or NULL pointer. NULL pointer defaults to a NetCDF/OPeNDAP reader
 */
CDFReader *CDFObjectStore::getCDFReader(CDataSource *dataSource, const char *fileName) {
  // Do we have a datareader defined in the configuration file?
  CDFReader *cdfReader = NULL;

  if (dataSource != NULL) {
    if (dataSource->cfgLayer->DataReader.size() > 0) {
      if (dataSource->cfgLayer->DataReader[0].elementValue == ("HDF5")) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Creating HDF5 reader");
        }
        cdfReader = new CDFHDF5Reader();
        CDFHDF5Reader *hdf5Reader = (CDFHDF5Reader *)cdfReader;
        hdf5Reader->enableKNMIHDF5toCFConversion();
        if (!dataSource->cfgLayer->DataReader[0].attr.useendtime.empty()) {
          if (CT::equalsIgnoreCase(dataSource->cfgLayer->DataReader[0].attr.useendtime, "true")) {
            hdf5Reader->enableKNMIHDF5UseEndTime();
          }
        }
        if (readsKNMIHDF5LightningGrid(dataSource)) {
          hdf5Reader->enableKNMIHDF5LightningGrid();
        }
      } else if (dataSource->cfgLayer->DataReader[0].elementValue == ("GEOJSON")) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Creating GEOJSON reader");
        }
        cdfReader = new CDFGeoJSONReader();
      } else if (dataSource->cfgLayer->DataReader[0].elementValue == ("PNG")) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Creating PNG reader");
        }
        cdfReader = new CDFPNGReader();
      } else if (dataSource->cfgLayer->DataReader[0].elementValue == ("CSV")) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Creating CSV reader");
        }
        cdfReader = new CDFCSVReader();
      } else if (dataSource->cfgLayer->DataReader[0].elementValue == ("KERCHUNK")) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Creating kerchunk reader");
        }
        cdfReader = new CDFKerchunkReader();
      }
    } else {
      cdfReader = getCDFReader(fileName);
    }
  }
  // Defaults to the netcdf reader
  if (cdfReader == NULL) {
    if (CDFOBJECTSTORE_DEBUG) {
      CDBDebug("Creating NetCDF reader");
    }
    cdfReader = new CDFNetCDFReader();
  }
  return cdfReader;
}

/**
 * Get a CDFReader based on fileName information, currently based on extension.
 * @param fileName The fileName
 * @return The CDFReader
 */
CDFReader *CDFObjectStore::getCDFReader(std::string fileName) {
  // Kerchunk reference files, on disk or over HTTP(S) / S3: a name ending in .kerchunk.json or a location with #mode=kerchunk.
  // Reference files with other names are read with <DataReader>KERCHUNK</DataReader> in the layer.
  if (CDFKerchunkReader::isKerchunkLocation(fileName)) {
    if (EXTRACT_HDF_NC_VERBOSE) {
      CDBDebug("Creating kerchunk reader");
    }
    return new CDFKerchunkReader();
  }

  fileName = CT::toLowerCase(fileName);
  if (!CT::startsWith(fileName, "http")) {
    if (CT::endsWith(fileName, ".h5")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating HDF5 reader with KNMI formt specification supported");
      }
      auto cdfReader = new CDFHDF5Reader();
      cdfReader->enableKNMIHDF5toCFConversion(); // Note enables HDF5toCDF conversion for KNMI files.
      return cdfReader;
    }
    if (CT::endsWith(fileName, ".he5")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating HDF EOS 5 reader");
      }
      return new CDFHDF5Reader();
    }
    if (CT::endsWith(fileName, ".hdf")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating HDF reader");
      }
      return new CDFHDF5Reader();
    }
    if (CT::endsWith(fileName, ".json") || CT::endsWith(fileName, ".geojson")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating GeoJSON reader");
      }
      return new CDFGeoJSONReader();
    }
    if (CT::endsWith(fileName, ".png")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating PNG reader");
      }
      return new CDFPNGReader();
    }
    if (CT::endsWith(fileName, "csv")) {
      if (EXTRACT_HDF_NC_VERBOSE) {
        CDBDebug("Creating CSV reader");
      }
      return new CDFCSVReader();
    }
  }

  // Defaults to the netcdf reader
  if (EXTRACT_HDF_NC_VERBOSE) {
    CDBDebug("Creating NetCDF reader %s", fileName.c_str());
  }
  return new CDFNetCDFReader();
}

CDFObject *CDFObjectStore::getCDFObjectHeader(CDataSource *dataSource, CServerParams *srvParams, const char *fileName, const bool cached) {
  if (srvParams == NULL) {
    CDBError("srvParams == NULL");
    return NULL;
  }

  return getCDFObject(dataSource, srvParams, fileName, false, cached);
}

CDFObject *CDFObjectStore::getCDFObjectHeaderPlain(CDataSource *dataSource, CServerParams *srvParams, const char *fileName, const bool cached) {
  if (srvParams == NULL) {
    CDBError("srvParams == NULL");
    return NULL;
  }

  return getCDFObject(dataSource, srvParams, fileName, true, cached);
}

/**
 * Get a CDFObject based with opened and configured CDF reader for a filename/OPeNDAP url and a dataSource.
 * @param dataSource The configured datasource or NULL pointer. NULL pointer defaults to a NetCDF/OPeNDAP reader
 * @param fileName The filename to read.
 */
CDFObject *CDFObjectStore::getCDFObject(CDataSource *dataSource, const char *fileName, const bool cached) { return getCDFObject(dataSource, NULL, fileName, false, cached); }

CDFObject *CDFObjectStore::getCDFObject(CDataSource *dataSource, CServerParams *srvParams, const char *fileName, bool plain, const bool cached) {
  std::string uniqueIDForFile = fileName;
  // The same lightning file is read as events or as grids, keep both apart in the cache
  if (readsKNMIHDF5LightningGrid(dataSource)) {
    uniqueIDForFile += "#lightninggrid";
  }

  if (srvParams == NULL && dataSource != NULL) {
    srvParams = dataSource->srvParams;
  }
  if (srvParams == NULL) {
    CDBError("getCDFObject:: srvParams is not set");
    throw(__LINE__);
  }
  if (cached) {
    for (size_t j = 0; j < fileNames.size(); j++) {
      if (fileNames[j] == uniqueIDForFile) {
        if (CDFOBJECTSTORE_DEBUG) {
          CDBDebug("Found CDFObject with filename %s", uniqueIDForFile.c_str());
        }
        return cdfObjects[j];
      }
    }
  }
  if (cdfObjects.size() > MAX_OPEN_FILES) {
    deleteCDFObject(fileNames[0]);
  }
  if (CDFOBJECTSTORE_DEBUG) {
    CDBDebug("Creating CDFObject with id %s", uniqueIDForFile.c_str());
  }

  // Open the object.
  if (CDFOBJECTSTORE_DEBUG) {
    CDBDebug("Opening %s", fileName);
  }

  // Open header

  const char *fileLocationToOpen = fileName;

  if (EXTRACT_HDF_NC_VERBOSE) {
    CDBDebug("Opening from file: %s", fileLocationToOpen);
  }

  // CDFObject not found: Create one
  CDFObject *cdfObject = new CDFObject();
  CDFReader *cdfReader = NULL;

  if (dataSource != NULL) {
    cdfReader = CDFObjectStore::getCDFReader(dataSource, fileLocationToOpen);
  } else {
    // Get a reader based on file extension
    cdfReader = CDFObjectStore::getCDFReader(fileLocationToOpen);
  }

  if (cdfReader == NULL) {
    if (dataSource != NULL) {
      CDBError("Unable to get a reader for source %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
    }
    delete cdfObject;
    throw(1);
  }

  cdfObject->attachCDFReader(cdfReader);

  int status = 0;
  try {
    status = cdfObject->open(fileLocationToOpen);
  } catch (int e) {
    CDBError("File error: Unable to open file [%s]", fileLocationToOpen);
    delete cdfObject;
    delete cdfReader;
    return NULL;
  }

  if (dataSource) {
    if (dataSource->cfgLayer) {
      // Apply NCML file to the datamodel */
      if (dataSource->cfgLayer->FilePath.size() == 1) {
        std::string ncmlFileName = dataSource->cfgLayer->FilePath[0].attr.ncml;
        if (!ncmlFileName.empty()) {
          CDBDebug("NCML: Applying NCML file %s", ncmlFileName.c_str());
          cdfObject->applyNCMLFile(ncmlFileName.c_str());
        }
      }
      if (dataSource->cfgLayer->Variable.size() > 0) {
        // Shorthand to variable configuration in the layer.
        for (auto &cfgVar: dataSource->cfgLayer->Variable) {
          if (CDFOBJECTSTORE_DEBUG) {
            CDBDebug("Checking variable %s", cfgVar.elementValue.c_str());
          }
          // Rename variable, if requested
          if (!cfgVar.attr.orgname.empty()) {
            CDF::Variable *var = cdfObject->getVar(cfgVar.attr.orgname);
            if (var == nullptr) {
              CDBError("Variable specified with orgname named [%s] not found in file", cfgVar.attr.orgname.c_str());
              delete cdfObject;
              delete cdfReader;
              return nullptr;
            }
            var->name = (cfgVar.elementValue);
            // HACK: We want it in the cache (so the store is responsible for cleaning it up), but we don't want it reused.
            uniqueIDForFile = uniqueIDForFile + "_" + CT::randomString(10).c_str();
          }
        }
      }
    }
  }

  if (status != 0) {
    // TODO in case of basic/digest authentication, username and password is currently also listed....
    CDBError("Unable to open file '%s'", fileLocationToOpen);
    delete cdfObject;
    delete cdfReader;
    return NULL;
  }

  // Push everything into the store
  if (cached) {
    fileNames.push_back(uniqueIDForFile);
    cdfObjects.push_back(cdfObject);
    cdfReaders.push_back(cdfReader);
  }

  if (plain == false) {
    bool formatConverterActive = false;

    if (!formatConverterActive)
      if (CConvertUGRIDMesh::convertUGRIDMeshHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertASCAT::convertASCATHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertADAGUCVector::convertADAGUCVectorHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertADAGUCPoint::convertADAGUCPointHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertKNMIH5EchoToppen::convertKNMIH5EchoToppenHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertCurvilinear::convertCurvilinearHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertHexagon::convertHexagonHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertGeoJSON::convertGeoJSONHeader(cdfObject) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertEProfile::convertEProfileHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertTROPOMI::convertTROPOMIHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertLatLonBnds::convertLatLonBndsHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
        CDBDebug("LatLonBnds found!");
      };

    if (!formatConverterActive)
      if (CConvertH5VolScan::convertH5VolScanHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };

    if (!formatConverterActive)
      if (CConvertLatLonGrid::convertLatLonGridHeader(cdfObject, srvParams) == 0) {
        formatConverterActive = true;
      };
  }

  return cdfObject;
}
CDFObjectStore *CDFObjectStore::getCDFObjectStore() {
  if (_cdfObjectStore == nullptr) {
    _cdfObjectStore = new CDFObjectStore();
  }
  return _cdfObjectStore;
};

void CDFObjectStore::deleteCDFObject(const std::string &fileName) {
  auto it = fileNames.begin();
  std::vector<ptrdiff_t> indicesToDelete;

  while ((it = std::find(it, fileNames.end(), fileName)) != fileNames.end()) {
    indicesToDelete.push_back(it - fileNames.begin());
    it++;
  }

  // indicesToDelete is ordered, we iterate over it in reverse order to delete from the back, to avoid issues with moves
  for (auto indexIter = indicesToDelete.rbegin(); indexIter != indicesToDelete.rend(); ++indexIter) {
    auto index = *indexIter;
    delete cdfObjects[index];
    cdfObjects[index] = nullptr;
    delete cdfReaders[index];
    cdfReaders[index] = nullptr;
    cdfReaders.erase(cdfReaders.begin() + index);
    fileNames.erase(fileNames.begin() + index);
    cdfObjects.erase(cdfObjects.begin() + index);
  }
}

/**
 * Clean the CDFObject store and throw away all readers and objects
 */
void CDFObjectStore::clear() {
  for (size_t j = 0; j < fileNames.size(); j++) {
    delete cdfObjects[j];
    cdfObjects[j] = NULL;
    delete cdfReaders[j];
    cdfReaders[j] = NULL;
  }
  fileNames.clear();
  cdfReaders.clear();
  cdfObjects.clear();
}

std::vector<std::string> CDFObjectStore::getListOfVisualizableVariables(CDFObject *cdfObject) {
  std::vector<std::string> variableList;

  if (cdfObject != NULL) {
    for (size_t j = 0; j < cdfObject->variables.size(); j++) {
      if (cdfObject->variables[j]->dimensionlinks.size() >= 2) {
        if (cdfObject->variables[j]->getAttributeNE("ADAGUC_SKIP") == NULL) {
          if (cdfObject->variables[j]->name != "lon" && cdfObject->variables[j]->name != "lat" && cdfObject->variables[j]->name != "lon_bounds" && cdfObject->variables[j]->name != "lat_bounds" &&
              cdfObject->variables[j]->name != "time_bounds" && cdfObject->variables[j]->name != "lon_bnds" && cdfObject->variables[j]->name != "lat_bnds" &&
              cdfObject->variables[j]->name != "time_bnds" && cdfObject->variables[j]->name != "time") {
            variableList.push_back(cdfObject->variables[j]->name.c_str());
          }
        }
      }
    }
  }
  return variableList;
}

int CDFObjectStore::getNumberOfOpenObjects() { return cdfObjects.size(); }

int CDFObjectStore::getMaxNumberOfOpenObjects() { return MAX_OPEN_FILES; }

void CDFObjectStore::registerCustomCDFObject(CDFObject *&cdfObject) {
  fileNames.push_back(CT::randomString(32).c_str());
  cdfObjects.push_back(cdfObject);
  cdfReaders.push_back(nullptr);
}