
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

static const bool CREQUEST_DEBUG = false;

#include "CRequest.h"
#include "CDataSource.h"
#include "CServerParams.h"
#include "CServerConfig_CPPXSD.h"
#include "COpenDAPHandler.h"
#include "CDBFactory.h"
#include "CAutoResource.h"
#include "CNetCDFDataWriter.h"
#include "CConvertGeoJSON.h"
#include "CCreateScaleBar.h"
#include "CHandleMetadata.h"
#include "CCreateTiles.h"
#include "LayerTypeLiveUpdate/LayerTypeLiveUpdate.h"
#include <CReadFile.h>
#include <cmath>
#include <stdexcept>
#include <unistd.h>
#include "Definitions.h"
#include "utils/LayerUtils.h"
#include "utils/DimensionAsLayers.h"
#include "utils/LayerMetadataStore.h"
#include <json_adaguc.h>
#include "utils/LayerMetadataToJson.h"
#include "utils/CRequestUtils.h"
#include "handleTileRequest.h"
#include <traceTimings/traceTimings.h>
#include "utils/serverutils.h"
#include "CCreateHistogram.h"
#include "CAutoConfigure.h"
#include "CDBFileScanner.h"
#include "CDFObjectStore.h"
#include "CDrawImage.h"
#include "CImageDataWriter.h"
#include "CStopWatch.h"
#include "CTime.h"
#include "CCDFStore.h"
#include "utils/DimensionKind.h"
#include "CGridFileDataWriter.h"

int CRequest::CGI = 0;

// Entry point for all runs
int CRequest::runRequest() {
  // Layers with a Dimension configured as aslayers are split into one layer per dimension value
  expandDimensionsAsLayers(srvParam);
  int status = process_querystring();
  CDFObjectStore::getCDFObjectStore()->clear();
  CConvertGeoJSON::clearFeatureStore();
  CDFStore::clear();
  CDBFactory::clear();
  return status;
}

int CRequest::process_wms_getmetadata_request() { return process_all_layers(); }

CServerParams *CRequest::getServerParams() { return srvParam; }

int CRequest::generateGetReferenceTimesDoc(std::string &result, CDataSource *dataSource) {
  auto refTimeList = getReferenceTimes(*dataSource);
  result = CT::printf("[\"%s\"]", CT::join(refTimeList).c_str());
  return 0;
}

int CRequest::process_wms_getlegendgraphic_request() { return process_all_layers(); }
int CRequest::process_wms_getfeatureinfo_request() { return process_all_layers(); }

int CRequest::process_wcs_getcoverage_request() { return process_all_layers(); }

int CRequest::generateOGCGetCapabilities(std::string &XMLdocument) {
  CXMLGen XMLGen;
  return XMLGen.OGCGetCapabilities(srvParam, XMLdocument);
}

int CRequest::generateGetReferenceTimes(CDataSource *dataSource) {
  std::string XMLdocument;

  int status = generateGetReferenceTimesDoc(XMLdocument, dataSource);

  if (status == CXMLGEN_FATAL_ERROR_OCCURED) return 1;

  if (srvParam->JSONP.length() == 0) {
    printf("%s%s%c%c\n", "Content-Type: application/json ", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
    printf("%s", XMLdocument.c_str());
  } else {
    printf("%s%s%c%c\n", "Content-Type: application/javascript ", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
    printf("%s(%s)", srvParam->JSONP.c_str(), XMLdocument.c_str());
  }

  return 0;
}

int CRequest::generateOGCDescribeCoverage(std::string &XMLdocument) {
  CXMLGen XMLGen;
  for (size_t j = 0; j < srvParam->requestedLayerNames.size(); j++) {
    CDBDebug("WCS_DESCRIBECOVERAGE %s", srvParam->requestedLayerNames[j].c_str());
  }
  return XMLGen.OGCGetCapabilities(srvParam, XMLdocument);
}

int CRequest::process_wms_getcap_request() {
  if (CREQUEST_DEBUG) {
    CDBDebug("WMS GETCAPABILITIES [%s]", srvParam->datasetLocation.c_str());
  }

  std::string XMLdocument;

  int status = generateOGCGetCapabilities(XMLdocument);

  if (status == CXMLGEN_FATAL_ERROR_OCCURED) return 1;

  const char *pszADAGUCWriteToFile = getenv("ADAGUC_WRITETOFILE");
  if (pszADAGUCWriteToFile != NULL) {
    writeFile(pszADAGUCWriteToFile, XMLdocument);
  } else {
    printf("%s%s%c%c\n", "Content-Type:text/xml", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
    printf("%s", XMLdocument.c_str());
  }

  return 0;
}

int CRequest::process_wms_getreferencetimes_request() {
  CDBDebug("WMS GETREFERENCETIMES [%s]", srvParam->datasetLocation.c_str());
  return process_all_layers();
}

int CRequest::process_wcs_getcap_request() {
  CDBDebug("WCS GETCAPABILITIES");
  return process_wms_getcap_request();
}

int CRequest::process_wcs_describecov_request() { return process_all_layers(); }

int CRequest::process_wms_getmap_request() {
  if (CREQUEST_DEBUG) {
    std::string message = "WMS GETMAP ";
    for (size_t j = 0; j < srvParam->requestedLayerNames.size(); j++) {
      if (j > 0) message += ",";
      CT::printfconcat(message, "(%zu) %s", j, srvParam->requestedLayerNames[j].c_str());
    }
    CDBDebug("%s", message.c_str());
  }
  return process_all_layers();
}

int CRequest::process_wms_gethistogram_request() {

  std::string message = "WMS GETHISTOGRAM ";
  for (size_t j = 0; j < srvParam->requestedLayerNames.size(); j++) {
    if (j > 0) message += ",";
    CT::printfconcat(message, "(%zu) %s", j, srvParam->requestedLayerNames[j].c_str());
  }
  CDBDebug("%s", message.c_str());

  return process_all_layers();
}

int CRequest::setDimValuesForDataSource(CDataSource *dataSource, CServerParams *srvParam) {
  if (CREQUEST_DEBUG) {
    CDBDebug("setDimValuesForDataSource");
  }
  int status = fillDimValuesForDataSource(dataSource, srvParam);
  if (status != 0) return status;

  return queryDimValuesForDataSource(dataSource, srvParam);
};

/** Initializes a required dimension's names and visibility from the layer configuration. */
static COGCDims makeRequiredDim(const CServerConfig::XMLE_Dimension &dimension) {
  COGCDims dim;
  dim.name = CT::toLowerCase(dimension.elementValue);
  dim.netCDFDimName = dimension.attr.name;
  dim.hidden = dimension.attr.hidden;
  return dim;
}

/** Resolves omitted dimensions using defaults compatible with the selected coordinates. */
int fillUnspecifiedDims(CDataSource *dataSource, CServerParams *srvParam) {
  for (const auto &dimension: dataSource->cfgLayer->Dimension) {
    std::string dimName = CT::toLowerCase(dimension.elementValue);

    const bool alreadyAdded = std::any_of(dataSource->requiredDims.begin(), dataSource->requiredDims.end(), [&dimName](const auto &requiredDim) { return requiredDim.name == dimName; });
    if (alreadyAdded) continue;

    std::string netCDFDimName(dimension.attr.name);
    if (netCDFDimName == "none") {
      continue;
    }
    /* A dimension where the default value is set to filetimedate should not be queried from the db */
    if (dimension.attr.defaultV == "filetimedate") {
      continue;
    }
    std::string tableName;
    const auto &filepath = dataSource->cfgLayer->FilePath[0];
    try {
      tableName = CDBFactory::getDBAdapter(srvParam->cfg)->getTableNameForPathFilterAndDimension(filepath.elementValue, filepath.attr.filter, netCDFDimName.c_str(), dataSource);
    } catch (int e) {
      CDBError("Unable to create tableName from '%s' '%s' '%s'", filepath.elementValue.c_str(), filepath.attr.filter.c_str(), netCDFDimName.c_str());
      return 1;
    }

    // Add the undefined dims to the srvParams as additional dims
    dataSource->requiredDims.push_back(makeRequiredDim(dimension));
    COGCDims &ogcDim = dataSource->requiredDims.back();

    const bool isReferenceTimeDimension = dimension.elementValue == "reference_time";

    CDBStore::Store *defaultStore = NULL;
    if (!isReferenceTimeDimension) {
      // Resolve each omitted coordinate within the files matching the other selected dimensions.
      // Newly resolved defaults constrain subsequent dimensions, keeping the combination compatible.
      const bool minimum = dimension.attr.defaultV == "min";
      defaultStore = CDBFactory::getDBAdapter(srvParam->cfg)->getDefaultDimensionValue(dataSource, netCDFDimName, minimum);
    } else {
      // Try to find a reference time closest to the given time value?

      // The current time is:
      std::string timeValue;
      std::string netcdfTimeDimName;
      for (const auto &requiredDim: dataSource->requiredDims) {
        if (requiredDim.name == "time") {
          timeValue = requiredDim.value;
          netcdfTimeDimName = requiredDim.netCDFDimName;
          break;
        }
      }
      if (timeValue.empty()) {
        defaultStore = CDBFactory::getDBAdapter(srvParam->cfg)->getMax(dimension.attr.name.c_str(), tableName.c_str());
      } else {
        // TIME is set! Get

        std::string timeTableName;
        try {
          timeTableName = CDBFactory::getDBAdapter(srvParam->cfg)->getTableNameForPathFilterAndDimension(filepath.elementValue, filepath.attr.filter, netcdfTimeDimName.c_str(), dataSource);
        } catch (int e) {
          CDBError("Unable to create tableName from '%s' '%s' '%s'", filepath.elementValue.c_str(), filepath.attr.filter.c_str(), netcdfTimeDimName.c_str());
          return 1;
        }

        defaultStore = CDBFactory::getDBAdapter(srvParam->cfg)->getReferenceTime(ogcDim.netCDFDimName.c_str(), netcdfTimeDimName.c_str(), timeValue.c_str(), timeTableName.c_str(), tableName.c_str());
      }
    }

    if (defaultStore == NULL || defaultStore->records.empty()) {
      delete defaultStore;
      CDBError("No matching dimension values for layer %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
      throw ServiceExceptionType::InvalidDimensionValue;
    }
    ogcDim.value = defaultStore->records[0].get(0);

    delete defaultStore;
  }
  return 0;
}

/** Normalizes a requested time value and applies configured time quantization. */
static int normalizeRequestedTime(COGCDims &ogcDim, const CServerConfig::XMLE_Dimension &dimension, const CDataSource *dataSource) {
  // Make nice time value 1970-01-01T00:33:26 --> 1970-01-01T00:33:26Z
  if (ogcDim.value.length() > 10 && ogcDim.value.at(10) == 'T') {
    if (ogcDim.value.length() == 19) {
      ogcDim.value += 'Z';
    }

    /* Try to make sense of other timestrings as well */
    if (CT::indexOf(ogcDim.value, "/") == -1 && CT::indexOf(ogcDim.value, ",") == -1) {
      if (CREQUEST_DEBUG) {
        CDBDebug("Got Time value [%s]", ogcDim.value.c_str());
      }

      try {
        CTime *ctime = CTime::GetCTimeEpochInstance();
        if (ctime == nullptr) {
          CDBError("Unable to get time instance");
          return 1;
        }
        double currentTimeAsEpoch = ctime->dateToOffset(ctime->freeDateStringToDate(ogcDim.value.c_str()));
        auto currentDateConverted = ctime->dateToISOString(ctime->getDate(currentTimeAsEpoch));
        ogcDim.value = currentDateConverted;
      } catch (int e) {
        CDBDebug("Unable to convert '%s' to epoch", ogcDim.value.c_str());
        return 1;
      }
      if (CREQUEST_DEBUG) {
        CDBDebug("Converted to Time value [%s]", ogcDim.value.c_str());
      }
    }
  }
  // If we have a dimension value quantizer adjust the value accordingly
  if (!dimension.attr.quantizeperiod.empty()) {
    CDBDebug("For dataSource %s found quantizeperiod %s", dataSource->layerName.c_str(), dimension.attr.quantizeperiod.c_str());
    std::string quantizemethod = "round";
    std::string quantizeperiod = dimension.attr.quantizeperiod;
    if (!dimension.attr.quantizemethod.empty()) {
      quantizemethod = dimension.attr.quantizemethod;
    }
    // Start time quantization with quantizeperiod and quantizemethod
    ogcDim.value = CTime::quantizeTimeToISO8601(ogcDim.value, quantizeperiod, quantizemethod);
  }
  return 0;
}

/** Adds explicitly requested dimensions, normalizes times, and resolves "current" values. */
static int fillRequestedDims(CDataSource *dataSource, CServerParams *srvParam) {
  /*
   * Get the number of required dims from the given dims
   * Check if all dimensions are given
   */
  if (CREQUEST_DEBUG) {
    CDBDebug("Get DIMS from query string");
  }
  for (auto &requestDim: srvParam->requestDims) requestDim.name = CT::toLowerCase(requestDim.name);

  const bool hasReferenceTimeDimension = std::ranges::any_of(dataSource->cfgLayer->Dimension, [](const auto &a) { return a.elementValue == "reference_time"; });

  for (auto &dimension: dataSource->cfgLayer->Dimension) {
    std::string dimName(dimension.elementValue);
    dimName = CT::toLowerCase(dimName);
    if (CREQUEST_DEBUG) {
      CDBDebug("dimName \"%s\"", dimName.c_str());
    }
    /* A dimension where the default value is set to filetimedate is not a required dim and should not be queried from the db */
    if (dimension.attr.defaultV == "filetimedate") continue;

    // Check if this dim is not already added
    const bool alreadyAdded = std::ranges::any_of(dataSource->requiredDims, [&dimName](const auto &requiredDim) { return requiredDim.name == dimName; });
    if (alreadyAdded) continue;

    const auto requestDimIt = std::ranges::find_if(srvParam->requestDims, [&dimName](const auto &requestDim) { return requestDim.name == dimName; });
    if (requestDimIt == srvParam->requestDims.end()) continue;
    const auto &requestDim = *requestDimIt;

    if (CREQUEST_DEBUG) {
      CDBDebug("DIM COMPARE: %s==%s", requestDim.name.c_str(), dimName.c_str());
    }

    // This dimension has been specified in the request, so the dimension has been found:

    dataSource->requiredDims.push_back(makeRequiredDim(dimension));
    COGCDims &ogcDim = dataSource->requiredDims.back();
    ogcDim.value = requestDim.value;
    ogcDim.queryValue = requestDim.value;

    if (ogcDim.name == "time" || ogcDim.name == "reference_time") {
      const int status = normalizeRequestedTime(ogcDim, dimension, dataSource);
      if (status != 0) return status;
    }

    if (ogcDim.value != "current") continue;

    std::string tableName;
    const auto &filepath = dataSource->cfgLayer->FilePath[0];
    try {
      tableName = CDBFactory::getDBAdapter(srvParam->cfg)->getTableNameForPathFilterAndDimension(filepath.elementValue, filepath.attr.filter, ogcDim.netCDFDimName.c_str(), dataSource);
    } catch (int e) {
      CDBError("Unable to create tableName from '%s' '%s' '%s'", filepath.elementValue.c_str(), filepath.attr.filter.c_str(), ogcDim.netCDFDimName.c_str());
      return 1;
    }

    // Models use the time closest to the system clock; other cases use the maximum coordinate.
    const bool useNearestTime = hasReferenceTimeDimension && dimension.elementValue == "time";
    CDBStore::Store *defaultStore = NULL;
    if (useNearestTime) {
      defaultStore = CDBFactory::getDBAdapter(srvParam->cfg)->getClosestDataTimeToSystemTime(ogcDim.netCDFDimName.c_str(), tableName.c_str());
    } else {
      defaultStore = CDBFactory::getDBAdapter(srvParam->cfg)->getMax(ogcDim.netCDFDimName.c_str(), tableName.c_str());
    }
    if (defaultStore == NULL) {
      // Preserve the existing distinction between observation and model errors.
      if (!hasReferenceTimeDimension) {
        CDBError("Unable to get max dimension value");
        return 1;
      }
      CDBError("Invalid dimension value for layer %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
      throw ServiceExceptionType::InvalidDimensionValue;
    }
    ogcDim.value = defaultStore->records[0].get(0);
    delete defaultStore;
    if (useNearestTime) {
      CDBDebug("%s %s", ogcDim.netCDFDimName.c_str(), ogcDim.value.c_str());
    }
  }
  if (CREQUEST_DEBUG) {
    CDBDebug("Get DIMS from query string ready");
  }
  return 0;
}

/** Applies configured fixed coordinates before resolving defaults for omitted dimensions. */
static void applyFixedDims(CDataSource *dataSource) {
  // Apply all fixed coordinates before resolving defaults that depend on them.
  // Add omitted fixed dimensions here as well, regardless of configuration order.
  for (const auto &cfgDim: dataSource->cfgLayer->Dimension) {
    if (cfgDim.attr.fixvalue.empty() || cfgDim.attr.name == "none" || cfgDim.attr.defaultV == "filetimedate") continue;
    const std::string dimName = CT::toLowerCase(cfgDim.elementValue);
    auto requiredDim = std::ranges::find_if(dataSource->requiredDims, [&dimName](const auto &dim) { return dim.name == dimName; });
    if (requiredDim == dataSource->requiredDims.end()) {
      dataSource->requiredDims.push_back(makeRequiredDim(cfgDim));
      requiredDim = dataSource->requiredDims.end() - 1;
    }
    CDBDebug("Forcing dimension %s from %s to %s", dimName.c_str(), requiredDim->value.c_str(), cfgDim.attr.fixvalue.c_str());
    requiredDim->value = cfgDim.attr.fixvalue;
    requiredDim->hasFixedValue = true;
  }
}

/** Normalizes selected timestamps and validates each value in time dimensions. */
static void normalizeAndValidateTimeDims(CDataSource *dataSource) {
  if (CREQUEST_DEBUG) {
    CDBDebug("Fix found time values");
  }

  for (auto &dim: dataSource->requiredDims) {
    if (getDimKindForServiceName(dim.name) != DimKind::Normal) {
      dim.isATimeDimension = true;
      // Database timestamps may use a space and omit the trailing Z.
      if (dim.value.length() > 12) {
        if (dim.value.at(10) == ' ') dim.value[10] = 'T';
        if (dim.value.at(10) == 'T' && dim.value.length() == 19) dim.value += 'Z';
      }
    }
    // FIXME: checkTimeFormat used to get called on every dim value, not just datetime. Check if this is required
    if (!dim.isATimeDimension) continue;

    const auto dimValues = CT::split(dim.value, ",");
    for (const auto &dimValue: dimValues) {
      if (!checkTimeFormat(dimValue)) {
        CDBError("Queried dimension %s=%s failed datetime regex", dim.name.c_str(), dim.value.c_str());
        throw ServiceExceptionType::InvalidDimensionValue;
      }
    }
  }
}

int CRequest::fillDimValuesForDataSource(CDataSource *dataSource, CServerParams *srvParam) {

  StopWatch_Measure("### [fillDimValuesForDataSource]");
  int status = 0;
  try {
    /*
     * Check if all tables are available, if not update the db
     */
    if (srvParam->isAutoResourceEnabled()) {
      status = CDBFactory::getDBAdapter(srvParam->cfg)->autoUpdateAndScanDimensionTables(dataSource);
      if (status != 0) {
        CDBError("makeDimensionTables checkAndUpdateDimTables failed");
        return status;
      }
    }

    dataSource->timeSteps.clear();
    status = fillRequestedDims(dataSource, srvParam);
    if (status != 0) return status;

    applyFixedDims(dataSource);

    /* Fill in the undefined dims */
    int status = fillUnspecifiedDims(dataSource, srvParam);
    if (status != 0) return status;

    normalizeAndValidateTimeDims(dataSource);

    // STOP NOW
  } catch (int i) {
    CDBError("%d", i);
    return 2;
  }

  if (dataSource->requiredDims.size() == 0) {
    dataSource->requiredDims.push_back(makeEmptyOGCDim());
  }

  if (CREQUEST_DEBUG) {
    for (size_t j = 0; j < dataSource->requiredDims.size(); j++) {
      auto requiredDim = dataSource->requiredDims[j];
      CDBDebug("dataSource->requiredDims[%lu][%s] = [%s] (%s)", j, requiredDim.name.c_str(), requiredDim.value.c_str(), requiredDim.netCDFDimName.c_str());
      CDBDebug("%s: %s === %s", requiredDim.name.c_str(), requiredDim.value.c_str(), requiredDim.queryValue.c_str());
    }
    CDBDebug("### [</fillDimValuesForDataSource>]");
  }

  // Use a short cache lifetime when a non-fixed dimension was resolved to a value different from the request.
  // Hidden dimensions (like a single height level) cannot be requested, their value belongs to the layer. Time dimensions can move on with new data.
  const bool hasNonFixedDimensionChanges = std::ranges::any_of(dataSource->requiredDims, [](const auto &requiredDim) {
    bool isFixed = requiredDim.hasFixedValue || (requiredDim.hidden && !requiredDim.isATimeDimension);
    return !isFixed && requiredDim.value != requiredDim.queryValue;
  });
  const auto cacheControlOption = hasNonFixedDimensionChanges ? CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE : CSERVERPARAMS_CACHE_CONTROL_OPTION_FULLYCACHEABLE;
  srvParam->setCacheControlOption(cacheControlOption);

  return 0;
}

int CRequest::queryDimValuesForDataSource(CDataSource *dataSource, CServerParams *srvParam) {

  try {
    CDBStore::Store *store = NULL;

    bool hasTileSettings = dataSource->cfgLayer->TileSettings.size() > 0;
    // A trajectory walks over the cells of one grid: it reads the source data, not the tiles.
    if (!srvParam->geoParams.crs.empty() && hasTileSettings && !srvParam->isTrajectory) {
      store = handleTileRequest(dataSource);
      if (store == nullptr || store->records.size() == 0) {
        CDBDebug("Unable to handleTileRequest");
        return 0;
      }
    } else {
      /* Do queries without boundingbox
         - If there are tilesettings configured, query all tiled and non tiled versions
         - If there are tilesettings configured, do not include tiles when no querybbox is defined.
      */
      dataSource->queryBBOX = false;
      dataSource->queryLevel = hasTileSettings ? 0 : -1;

      int maxQueryResultLimit = getMaxQueryLimit(*dataSource);

      store = CDBFactory::getDBAdapter(srvParam->cfg)->getFilesAndIndicesForDimensions(dataSource, maxQueryResultLimit, true);
    }

    if (store == NULL) {
      CDBError("Invalid dimension value for layer %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
      throw ServiceExceptionType::InvalidDimensionValue;
    }
    if (store->records.size() == 0) {
      delete store;
      if (dataSource->queryBBOX) {
        // No tiles found can mean that we are outside an area. TODO check whether this has to to with wrong dims or
        // with missing area.
        CDBDebug("No tiles found can mean that we are outside an area. TODO check whether this has to to with wrong "
                 "dims or with missing area.");
        CDBDebug("dataSource->requiredDims.size() %lu", dataSource->requiredDims.size());
        for (const auto &requiredDim: dataSource->requiredDims) {
          CDBDebug("  [%s] = [%s]", requiredDim.netCDFDimName.c_str(), requiredDim.value.c_str());
        }
        return 0;
      }
      CDBError("Store has no results. Invalid dimension value for layer %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
      throw ServiceExceptionType::InvalidDimensionValue;
    }

    for (auto &record: store->records) {
      dataSource->addStep(record.values.at(0));
      if (CREQUEST_DEBUG) {
        CDBDebug("Step: [%s]", record.values.at(0).c_str());
      }
      // For each timesteps a new set of dimensions is added with corresponding dim array indices.
      for (size_t i = 0; i < dataSource->requiredDims.size(); i++) {
        const auto &value = record.values.at(1 + i * 2);
        size_t idx = size_t(atoi(record.values.at(2 + i * 2).c_str()));
        dataSource->getCDFDims()->push_back({.name = dataSource->requiredDims[i].netCDFDimName, .value = value, .index = idx});
        if (CREQUEST_DEBUG) {
          CDBDebug("queryDimValuesForDataSource dataSource->queryBBOX %s for step %d/%d", dataSource->layerName.c_str(), dataSource->getCurrentTimeStep(), dataSource->getNumTimeSteps());
          CDBDebug("  [%s][%d] = [%s]", dataSource->requiredDims[i].netCDFDimName.c_str(), atoi(record.values.at(2 + i * 2).c_str()), value.c_str());
        }
        auto it = std::find_if(dataSource->requiredDims[i].uniqueValues.begin(), dataSource->requiredDims[i].uniqueValues.end(), [&value](std::string &a) { return a == value; });
        // Check if not already there. TODO: Would be nice to turn into a set.
        if (it == dataSource->requiredDims[i].uniqueValues.end()) {
          dataSource->requiredDims[i].uniqueValues.push_back(value);
        }
      }
    }

    delete store;
  } catch (int i) {
    CDBError("Exception %d in queryDimValuesForDataSource", i);
    throw i;
  }
  if (CREQUEST_DEBUG) {
    CDBDebug("Datasource has %d steps", dataSource->getNumTimeSteps());
  }
  StopWatch_Measure("[/setDimValuesForDataSource]");
  return 0;
}

int CRequest::process_all_layers() {
  std::string pathFileName;

  // No layers defined, so maybe the DescribeCoverage request did not define any coverages...
  if (srvParam->requestedLayerNames.size() == 0) {
    if (srvParam->requestType == REQUEST_WCS_DESCRIBECOVERAGE) {
      // Therefore we read all the coverages, we do this by defining WMSLayers, as if the user entered in the coverages
      // section all layers.
      srvParam->requestType = REQUEST_WCS_DESCRIBECOVERAGE;
      for (size_t j = 0; j < srvParam->cfg->Layer.size(); j++) {
        srvParam->requestedLayerNames.push_back(makeUniqueLayerName(&srvParam->cfg->Layer[j]));
      }
    } else {
      CDBError("No layers/coverages defined");
      return 1;
    }
  } else {
    // Otherwise WMSLayers are defined by the user, so we need only the selection the user has made
    if (srvParam->requestedLayerNames.size() == 0) {
      CDBError("No layers/coverages defined");
      return 1;
    }

    // Loop through all layers as request in the request
    for (size_t layerIndex = 0; layerIndex < srvParam->requestedLayerNames.size(); layerIndex++) {
      std::string requestedLayerName = srvParam->requestedLayerNames[layerIndex];
      auto cfgLayer = findLayerConfigForRequestedLayer(srvParam, requestedLayerName);
      if (cfgLayer == nullptr) {

        // Do not set status code for a missing layer to 404 when we request GetCapabilities
        // GetCapabilities should return statuscode 200 with layers that work.
        if (srvParam->requestType != REQUEST_WMS_GETCAPABILITIES && srvParam->requestType != REQUEST_WCS_GETCAPABILITIES && srvParam->requestType != REQUEST_WCS_DESCRIBECOVERAGE) {
          setExceptionType(ServiceExceptionType::InvalidLayer);
          CDBError("Layer [%s] not found", requestedLayerName.c_str());
        } else {
          CDBDebug("Layer [%s] not found", requestedLayerName.c_str());
        }
        return 1;
      }

      if (cfgLayer != nullptr) {
        std::string layerName = makeUniqueLayerName(cfgLayer);
        if (layerName == requestedLayerName) {
          if (this->addDataSources(cfgLayer, layerIndex) != 0) {
            CDBError("Unable to create datasources for %s", layerName.c_str());
            return 1;
          }
        }
      }
    }
  }

  int status;
  if (srvParam->serviceType == SERVICE_WMS) {
    if (srvParam->geoParams.width > MAX_IMAGE_WIDTH) {
      CDBError("Parameter WIDTH must be smaller than %d", MAX_IMAGE_WIDTH);
      return 1;
    }
    if (srvParam->geoParams.height > MAX_IMAGE_HEIGHT) {
      CDBError("Parameter HEIGHT must be smaller than %d", MAX_IMAGE_HEIGHT);
      return 1;
    }
  }

  if (srvParam->serviceType == SERVICE_WCS) {
    if (srvParam->requestType == REQUEST_WCS_DESCRIBECOVERAGE) {
      std::string XMLDocument;
      status = generateOGCDescribeCoverage(XMLDocument);
      if (status == CXMLGEN_FATAL_ERROR_OCCURED) return 1;
      const char *pszADAGUCWriteToFile = getenv("ADAGUC_WRITETOFILE");
      if (pszADAGUCWriteToFile != NULL) {
        writeFile(pszADAGUCWriteToFile, XMLDocument);
      } else {
        printf("%s%s%c%c\n", "Content-Type:text/xml", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
        printf("%s", XMLDocument.c_str());
      }
      return 0;
    }
  }

  // Set layer types for all datasources
  if (this->determineTypesForDataSources() != 0) {
    return 1;
  }

  // Try to find BBOX automatically, when not provided.
  this->autoDetectBBOX();

  auto firstDataSource = dataSources[0];
  /**************************************/
  /* Handle WMS Getmap database request */
  /**************************************/
  if (firstDataSource->dLayerType == CConfigReaderLayerTypeDataBase || firstDataSource->dLayerType == CConfigReaderLayerTypeGraticule ||
      firstDataSource->dLayerType == CConfigReaderLayerTypeBaseLayer || (firstDataSource->dLayerType == CConfigReaderLayerTypeLiveUpdate && srvParam->requestType != REQUEST_WMS_GETMAP)) {
    try {
      for (size_t d = 0; d < dataSources.size(); d++) {
        dataSources[d]->setTimeStep(0);
      }
      int status = 0;
      if (srvParam->requestType == REQUEST_WMS_GETMAP) {
        status = this->handleGetMapRequest(firstDataSource);
      }

      if (srvParam->requestType == REQUEST_WCS_GETCOVERAGE) {
        status = handleGetCoverageRequest(firstDataSource);
      }

      if (srvParam->requestType == REQUEST_WMS_GETFEATUREINFO) {
        if (firstDataSource->dLayerType == CConfigReaderLayerTypeLiveUpdate) {
          srvParam->dFound_BBOX = 1;
          layerTypeLiveUpdateRender(firstDataSource, srvParam);
        } else {
          CImageDataWriter imageDataWriter;
          status = imageDataWriter.init(srvParam, firstDataSource, firstDataSource->getNumTimeSteps());
          if (status != 0) throw(__LINE__);
          status = imageDataWriter.getFeatureInfo(dataSources, 0, int(srvParam->dX), int(srvParam->dY));
          if (status != 0) throw(__LINE__);
          status = imageDataWriter.end();
          if (status != 0) throw(__LINE__);
        }
      }

      // WMS Getlegendgraphic
      if (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {
        CImageDataWriter imageDataWriter;
        status = imageDataWriter.init(srvParam, firstDataSource, 1);
        if (status != 0) throw(__LINE__);
        bool rotate = srvParam->geoParams.width > srvParam->geoParams.height;
        status = imageDataWriter.createLegend(firstDataSource, &imageDataWriter.drawImage, rotate);
        if (status != 0) throw(__LINE__);
        status = imageDataWriter.end();
        if (status != 0) throw(__LINE__);
      }

      // WMS GETHISTOGRAM
      if (srvParam->requestType == REQUEST_WMS_GETHISTOGRAM) {
        CCreateHistogram histogramCreator;
        CDBDebug("REQUEST_WMS_GETHISTOGRAM");

        try {
          status = histogramCreator.init(srvParam, firstDataSource, firstDataSource->getNumTimeSteps());
          if (status != 0) throw(__LINE__);
        } catch (int e) {
          CDBError("Exception code %d", e);
          throw(__LINE__);
        }

        try {
          status = histogramCreator.addData(dataSources);
        } catch (int e) {
          CDBError("Exception code %d", e);
          throw(__LINE__);
        }
        if (status != 0) throw(__LINE__);

        try {
          status = histogramCreator.end();
          if (status != 0) throw(__LINE__);
        } catch (int e) {
          CDBError("Exception code %d", e);
          throw(__LINE__);
        }
      }

      // WMS GetMetaData
      if (srvParam->requestType == REQUEST_WMS_GETMETADATA) {
        CDataReader reader;
        status = reader.open(firstDataSource, CNETCDFREADER_MODE_OPEN_HEADER);
        if (status != 0) {
          CDBError("Could not open file: %s", firstDataSource->getFileName().c_str());
          throw(__LINE__);
        }
        std::string dumpString = CDF::dump(firstDataSource->getDataObject(0)->cdfObject);
        std::string cacheControl = srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_NOCACHE);
        printf("%s%s%c%c\n", "Content-Type: text/plain", cacheControl.c_str(), 13, 10);
        printf("%s", dumpString.c_str());
        reader.close();
        return 0;
      }

      if (srvParam->requestType == REQUEST_WMS_GETREFERENCETIMES) {
        status = generateGetReferenceTimes(firstDataSource);
        if (status != 0) {
          throw(__LINE__);
        }
      }
    } catch (int i) {
      // Exception thrown: Cleanup and return;
      CDBError("Returning from line %d", i);
      return 1;
    }
  } else if (firstDataSource->dLayerType == CConfigReaderLayerTypeLiveUpdate) {
    try {
      layerTypeLiveUpdateRender(firstDataSource, srvParam);
    } catch (int e) {
      CDBError("Exception in layerTypeLiveUpdateRender %d", e);
      return 1;
    }
  } else {
    CDBError("Unknown layer type");
  }
  //}

  return 0;
}

int CRequest::process_querystring() {

  StopWatch_Measure("Start processing query string");

  if (srvParam == nullptr || srvParam->cfg == nullptr || srvParam->cfg->WMS.size() != 1) {
    CDBError("WMS element has not been configured");
    return 1;
  }
  if (srvParam->cfg->WCS.size() != 1) {
    CDBError("WCS element has not been configured");
    return 1;
  }

  setErrorMode(ServiceExceptionMode::ExceptionPlainText);
  std::string SERVICE, REQUEST, trajectoryCoords;

  int dFound_Width = 0;
  int dFound_Height = 0;
  int dFound_X = 0;
  int dFound_Y = 0;
  int dFound_I = 0;
  int dFound_J = 0;
  int dFound_RESX = 0;
  int dFound_RESY = 0;

  int dFound_SRS = 0;
  int dFound_CRS = 0;
  int dFound_RESPONSE_CRS = 0;

  int dFound_Request = 0;
  int dFound_Service = 0;
  int dFound_Format = 0;
  int dFound_InfoFormat = 0;
  int dFound_Transparent = 0;
  int dFound_BGColor = 0;
  int dErrorOccured = 0;
  int dFound_WMSLAYERS = 0;
  int dFound_WCSCOVERAGE = 0;
  int dFound_Version = 0;
  int dFound_Exceptions = 0;
  int dFound_Styles = 0;
  int dFound_Style = 0;
  int dFound_JSONP = 0;

  int dFound_autoResourceLocation = 0;

  const char *pszQueryString = getenv("QUERY_STRING");

  /**
   * Check for OPENDAP
   */
  if (srvParam->cfg->OpenDAP.size() == 1) {
    if (srvParam->cfg->OpenDAP[0].attr.enabled == "true") {
      std::string defaultPath = "opendap";
      if (srvParam->cfg->OpenDAP[0].attr.path.empty() == false) {
        defaultPath = srvParam->cfg->OpenDAP[0].attr.path;
      }
      const char *SCRIPT_NAME = getenv("SCRIPT_NAME");
      const char *REQUEST_URI = getenv("REQUEST_URI");
      if (SCRIPT_NAME != NULL && REQUEST_URI != NULL) {
        size_t SCRIPT_NAME_length = strlen(SCRIPT_NAME);
        size_t REQUEST_URI_length = strlen(REQUEST_URI);
        if (REQUEST_URI_length > SCRIPT_NAME_length + 1) {
          std::string dapPath = REQUEST_URI + (SCRIPT_NAME_length + 1);

          if (CT::indexOf(dapPath, defaultPath.c_str()) == 0) {
            // THIS is OPENDAP!
            auto items = CT::split(dapPath, "?");
            if (items.size() > 0) {
              COpenDAPHandler opendapHandler;
              opendapHandler.handleOpenDAPRequest(items[0].c_str(), pszQueryString, srvParam);
              return 0;
            }
          }
        }
      }
    }
  }

  // An unset QUERY_STRING (e.g. running adagucserver from the command line) is handled like an empty one
  std::string queryString = CT::fromCharPointer(pszQueryString);
  if (queryString.empty()) {
    queryString = "SERVICE=WMS&request=getcapabilities";
    CGI = 0;
  } else {
    CGI = 1;
  }

  // Split before decoding, so an encoded '&' (%26) inside a value (e.g. STYLESHEET xml) stays part of that value
  auto parameters = CT::split(queryString, "&");
  for (auto &parameter: parameters) {
    parameter = CT::decodeURL(parameter);
  }

  if (CREQUEST_DEBUG) {
    CDBDebug("Parsing query string parameters");
  }
  for (size_t j = 0; j < parameters.size(); j++) {
    std::string uriKeyUpperCase;
    std::string uriValue;

    int equalPos = CT::indexOf(parameters[j], "="); // split("=");

    if (equalPos != -1) {
      uriKeyUpperCase = CT::substring(parameters[j], 0, equalPos);
      uriValue = parameters[j].c_str() + equalPos + 1;
    } else {
      uriKeyUpperCase = parameters[j];
    }

    uriKeyUpperCase = CT::toUpperCase(uriKeyUpperCase);

    if (uriKeyUpperCase == "STYLES") {
      if (dFound_Styles == 0) {
        if (!uriValue.empty()) {
          srvParam->Styles = uriValue;
        } else
          srvParam->Styles = ("");
        dFound_Styles = 1;
      } else {
        CDBError("ADAGUC Server: Styles already defined");
        dErrorOccured = 1;
      }
    }
    // Style parameter
    if (uriKeyUpperCase == "STYLE") {
      if (dFound_Style == 0) {
        if (!uriValue.empty()) {
          srvParam->Style = uriValue;
        } else
          srvParam->Style = ("");
        dFound_Style = 1;
      } else {
        CDBError("ADAGUC Server: Style already defined");
        dErrorOccured = 1;
      }
    }
    // Stylesheet parameter, for now only stored; will carry encoded style xml
    if (uriKeyUpperCase == "STYLESHEET") {
      srvParam->styleSheet = uriValue;
    }
    if (!uriValue.empty()) {
      if (uriKeyUpperCase == "COORDS") trajectoryCoords = uriValue;
      // BBOX Parameters
      if (uriKeyUpperCase == "BBOX") {
        auto bboxvalues = CT::split(CT::replace(uriValue, "%2C", ","), ",");
        if (bboxvalues.size() == 4) {
          srvParam->geoParams.bbox.left = atof(bboxvalues[0].c_str());
          srvParam->geoParams.bbox.bottom = atof(bboxvalues[1].c_str());
          srvParam->geoParams.bbox.right = atof(bboxvalues[2].c_str());
          srvParam->geoParams.bbox.top = atof(bboxvalues[3].c_str());

        } else {
          CDBError("ADAGUC Server: Invalid BBOX values");
          dErrorOccured = 1;
        }
        srvParam->dFound_BBOX = 1;
      }
      if (uriKeyUpperCase == "BBOXWIDTH") {

        srvParam->geoParams.bbox.left = 0;
        srvParam->geoParams.bbox.bottom = 0;
        srvParam->geoParams.bbox.right = CT::toDouble(uriValue);
        srvParam->geoParams.bbox.top = CT::toDouble(uriValue);

        srvParam->dFound_BBOX = 1;
      }

      if (uriKeyUpperCase == "FIGWIDTH") {
        srvParam->figWidth = atoi(uriValue.c_str());
        if (srvParam->figWidth < 1) srvParam->figWidth = -1;
      }
      if (uriKeyUpperCase == "FIGHEIGHT") {
        srvParam->figHeight = atoi(uriValue.c_str());
        if (srvParam->figHeight < 1) srvParam->figHeight = -1;
      }

      // Width Parameters
      if (uriKeyUpperCase == "WIDTH") {
        srvParam->geoParams.width = atoi(uriValue.c_str());
        if (srvParam->geoParams.width < 1) {
          CDBError("ADAGUC Server: Parameter Width should be at least 1");
          dErrorOccured = 1;
        }
        dFound_Width = 1;
        srvParam->dFound_WidthOrHeight = true;
      }
      // Height Parameters
      if (uriKeyUpperCase == "HEIGHT") {
        srvParam->geoParams.height = atoi(uriValue.c_str());
        if (srvParam->geoParams.height < 1) {
          CDBError("ADAGUC Server: Parameter Height should be at least 1");
          dErrorOccured = 1;
        }

        dFound_Height = 1;
        srvParam->dFound_WidthOrHeight = true;
      }
      // MAXCELLS: the largest number of cells of a WCS coverage, see CServerParams::wcsMaxCells. The EDR service sends it with the
      // requests of a cube query, for its limit on the size of a cube.
      if (uriKeyUpperCase == "MAXCELLS") {
        char *end = nullptr;
        long long maxCells = strtoll(uriValue.c_str(), &end, 10);
        if (uriValue.empty() || *end != 0 || maxCells < 1) {
          CDBError("ADAGUC Server: Parameter MAXCELLS should be a whole number of at least 1");
          dErrorOccured = 1;
        } else {
          srvParam->wcsMaxCells = (size_t)maxCells;
        }
      }
      // RESX Parameters
      if (uriKeyUpperCase == "RESX") {
        srvParam->dfResX = atof(uriValue.c_str());
        if (srvParam->dfResX == 0) {
          CDBError("ADAGUC Server: Parameter RESX should not be zero");
          dErrorOccured = 1;
        }
        dFound_RESX = 1;
      }
      // RESY Parameters
      if (uriKeyUpperCase == "RESY") {
        srvParam->dfResY = atof(uriValue.c_str());
        if (srvParam->dfResY == 0) {
          CDBError("ADAGUC Server: Parameter RESY should not be zero");
          dErrorOccured = 1;
        }
        dFound_RESY = 1;
      }

      // X/I Parameters
      if (strncmp(uriKeyUpperCase.c_str(), "X", 1) == 0 && uriKeyUpperCase.length() == 1) {
        srvParam->dX = atof(uriValue.c_str());
        dFound_X = 1;
      }
      if (strncmp(uriKeyUpperCase.c_str(), "I", 1) == 0 && uriKeyUpperCase.length() == 1) {
        srvParam->dX = atof(uriValue.c_str());
        dFound_I = 1;
      }
      // Y/J Parameter
      if (strncmp(uriKeyUpperCase.c_str(), "Y", 1) == 0 && uriKeyUpperCase.length() == 1) {
        srvParam->dY = atof(uriValue.c_str());
        dFound_Y = 1;
      }
      if (strncmp(uriKeyUpperCase.c_str(), "J", 1) == 0 && uriKeyUpperCase.length() == 1) {
        srvParam->dY = atof(uriValue.c_str());
        dFound_J = 1;
      }
      // SRS / CRS Parameters
      if (uriKeyUpperCase == "SRS") {
        if (uriValue.length() > 2) {
          srvParam->geoParams.crs = (uriValue);
          dFound_SRS = 1;
        }
      }
      if (uriKeyUpperCase == "CRS") {
        if (uriValue.length() > 2) {
          srvParam->geoParams.crs = (uriValue);
          dFound_CRS = 1;
        }
      }

      if (uriKeyUpperCase == "RESPONSE_CRS") {
        if (uriValue.length() > 2) {
          srvParam->responceCrs = (uriValue);
          dFound_RESPONSE_CRS = 1;
        }
      }

      // DIM Params
      int foundDim = -1;
      if (uriKeyUpperCase == "TIME" || uriKeyUpperCase == "ELEVATION") {
        foundDim = 0;
      } else if (CT::indexOf(uriKeyUpperCase, "DIM_") == 0) {
        // We store the OGCdim without the DIM_ prefix
        foundDim = 4;
      }
      if (foundDim != -1) {
        const char *ogcDimName = uriKeyUpperCase.c_str() + foundDim;
        auto it = std::find_if(srvParam->requestDims.begin(), srvParam->requestDims.end(), [&ogcDimName](OGCURIDims &ogcDim) { return ogcDim.name == ogcDimName; });
        if (it != srvParam->requestDims.end()) {
          (*it).value = uriValue;
          CDBDebug("OGC Dim %s reused", ogcDimName);
        } else {
          srvParam->requestDims.push_back({.name = ogcDimName, .value = uriValue});
        }
      }

      // FORMAT parameter
      if (uriKeyUpperCase == "FORMAT") {
        if (dFound_Format == 0) {
          if (uriValue.length() > 1) {
            srvParam->Format = (uriValue);
            dFound_Format = 1;
          }
        } else {
          CDBError("ADAGUC Server: FORMAT already defined");
          dErrorOccured = 1;
        }
      }

      // INFO_FORMAT parameter
      if (uriKeyUpperCase == "INFO_FORMAT") {
        if (dFound_InfoFormat == 0) {
          if (uriValue.length() > 1) {
            srvParam->InfoFormat = uriValue;
            dFound_InfoFormat = 1;
          }
        } else {
          CDBError("ADAGUC Server: INFO_FORMAT already defined");
          dErrorOccured = 1;
        }
      }

      // TRANSPARENT parameter
      if (uriKeyUpperCase == "TRANSPARENT") {
        if (dFound_Transparent == 0) {
          if (uriValue.length() > 1) {
            if (CT::toLowerCase(uriValue) == "true") {
              srvParam->Transparent = true;
            }
            dFound_Transparent = 1;
          }
        } else {
          CDBError("ADAGUC Server: TRANSPARENT already defined");
          dErrorOccured = 1;
        }
      }
      // BGCOLOR parameter
      if (uriKeyUpperCase == "BGCOLOR") {
        if (dFound_BGColor == 0) {
          if (uriValue.length() > 1) {
            srvParam->BGColor = uriValue;
            dFound_BGColor = 1;
          }
        } else {
          CDBError("ADAGUC Server: FORMAT already defined");
          dErrorOccured = 1;
        }
      }

      // Version parameter
      if (uriKeyUpperCase == "VERSION") {
        if (dFound_Version == 0) {
          if (uriValue.length() > 1) {
            Version = uriValue;
            dFound_Version = 1;
          }
        }
        // ARCGIS user Friendliness, version can be defined multiple times.
        /*else{
          CDBError("ADAGUC Server: Version already defined");
          dErrorOccured=1;
        }*/
      }

      // Exceptions parameter
      if (uriKeyUpperCase == "EXCEPTIONS") {
        if (dFound_Exceptions == 0) {
          if (uriValue.length() > 1) {
            Exceptions = uriValue;
            dFound_Exceptions = 1;
          }
        } else {
          CDBError("ADAGUC Server: Exceptions already defined");
          dErrorOccured = 1;
        }
      }

      // Local file source parameter
      if (dFound_autoResourceLocation == 0) {
        if (uriKeyUpperCase == "SOURCE") {
          if (srvParam->autoResourceLocation.empty()) {
            auto hashList = CT::split(uriValue, "#");
            if (hashList.size() > 0) {

              srvParam->autoResourceLocation = (hashList[0]);
            }
          }
          dFound_autoResourceLocation = 1;
        }
      }

      // WMS Layers parameter
      if (uriKeyUpperCase == "LAYERS" || uriKeyUpperCase == "LAYER") {
        srvParam->requestedLayerNames = CT::split(uriValue, ",");
        dFound_WMSLAYERS = 1;
      }

      // WMS Layer parameter
      if (uriKeyUpperCase == "QUERY_LAYERS") {
        srvParam->requestedLayerNames = CT::split(uriValue, ",");
        dFound_WMSLAYERS = 1;
      }
      // WCS Coverage parameter
      if (uriKeyUpperCase == "COVERAGE") {
        if (srvParam->requestedLayerNames.size() > 0) {
          CDBError("ADAGUC Server: COVERAGE already defined");
          dErrorOccured = 1;
        } else {
          srvParam->requestedLayerNames = CT::split(uriValue, ",");
        }
        dFound_WCSCOVERAGE = 1;
      }

      // Service parameters
      if (uriKeyUpperCase == "SERVICE") {
        SERVICE = (CT::toUpperCase(uriValue));
        dFound_Service = 1;
      }
      // Request parameters
      if (uriKeyUpperCase == "REQUEST") {
        REQUEST = (CT::toUpperCase(uriValue));
        dFound_Request = 1;
      }

      // debug Parameters
      if (uriKeyUpperCase == "DEBUG") {
        if (uriValue == "ON") {
          printf("%s%c%c\n", "Content-Type:text/plain", 13, 10);
          printf("Debug mode:ON\nDebug messages:<br>\r\n\n");
        }
      }

      if (uriKeyUpperCase == "TITLE") {
        if (uriValue.length() > 0) {
          srvParam->mapTitle = uriValue;
        }
      }
      if (uriKeyUpperCase == "SUBTITLE") {
        if (uriValue.length() > 0) {
          srvParam->mapSubTitle = uriValue;
        }
      }
      if (uriKeyUpperCase == "SHOWDIMS") {
        if (CT::toLowerCase(uriValue) != "false") {
          srvParam->showDimensionsInImage = true;
        }
      }
      if (uriKeyUpperCase == "SHOWLEGEND") {
        if (CT::toLowerCase(uriValue) != "false") {
          srvParam->showLegendInImage = CT::toLowerCase(uriValue);
        }
      }
      if (uriKeyUpperCase == "SHOWSCALEBAR") {
        if (CT::toLowerCase(uriValue) == "true") {
          srvParam->showScaleBarInImage = true;
        }
      }
      if (uriKeyUpperCase == "SHOWNORTHARROW") {
        if (CT::toLowerCase(uriValue) == "true") {
          srvParam->showNorthArrow = true;
        }
      }

      // http://www.resc.rdg.ac.uk/trac/ncWMS/wiki/WmsExtensions
      if (uriKeyUpperCase == "OPACITY") {
        srvParam->wmsExtensions.opacity = CT::toDouble(uriValue);
      }
      if (uriKeyUpperCase == "COLORSCALERANGE") {
        auto valuesC = CT::split(uriValue, ",");
        if (valuesC.size() == 2) {
          srvParam->wmsExtensions.colorScaleRangeMin = atof(valuesC[0].c_str());
          srvParam->wmsExtensions.colorScaleRangeMax = atof(valuesC[1].c_str());
          srvParam->wmsExtensions.colorScaleRangeSet = true;
        }
      }
      if (uriKeyUpperCase == "NUMCOLORBANDS") {
        srvParam->wmsExtensions.numColorBands = atof(uriValue.c_str());
        srvParam->wmsExtensions.numColorBandsSet = true;
      }
      if (uriKeyUpperCase == "LOGSCALE") {
        if (CT::toLowerCase(uriValue) == "true") {
          srvParam->wmsExtensions.logScale = true;
        }
      }
      // JSONP parameter
      if (uriKeyUpperCase == "JSONP") {
        if (dFound_JSONP == 0) {
          if (uriValue.length() > 1) {
            // The JSONP value is reflected verbatim into the response body as a JS function call: restrict to a
            // safe identifier charset so it cannot be used to inject arbitrary script/HTML content.
            if (checkForValidTokens(uriValue, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_$.") == false) {
              CDBError("ADAGUC Server: JSONP callback name contains invalid characters");
              dErrorOccured = 1;
              setExceptionType(ServiceExceptionType::UnprocessableEntity);
            } else {
              srvParam->JSONP = uriValue;
            }
            dFound_JSONP = 1;
          }
        } else {
          CDBError("ADAGUC Server: JSONP already defined");
          dErrorOccured = 1;
        }
      }
    }
  }

  if (dFound_Width == 0 && dFound_Height == 0) {
    if (srvParam->dFound_BBOX && dFound_RESX && dFound_RESY) {
      srvParam->geoParams.width = int(((srvParam->geoParams.bbox.right - srvParam->geoParams.bbox.left) / srvParam->dfResX));
      srvParam->geoParams.height = int(((srvParam->geoParams.bbox.bottom - srvParam->geoParams.bbox.top) / srvParam->dfResY));
      srvParam->geoParams.height = abs(srvParam->geoParams.height);
      if (CREQUEST_DEBUG) {
        CDBDebug("Calculated width height based on resx resy %d,%d", srvParam->geoParams.width, srvParam->geoParams.height);
      }
    }
  }
  if (CREQUEST_DEBUG) {
    CDBDebug("Finished parsing query string parameters");
  }
  StopWatch_Measure("query string processed");

  if (!srvParam->styleSheet.empty()) {
    const char *styleSheetEnable = getenv("ADAGUC_STYLESHEET_ENABLE");
    if (styleSheetEnable == nullptr || std::string_view(styleSheetEnable) != "TRUE") {
      CDBError("ADAGUC Server: STYLESHEET is not enabled on this server");
      dErrorOccured = 1;
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
    } else if (srvParam->requestedLayerNames.size() > 1) {
      // The STYLESHEET style applies to every layer, so only one layer is allowed
      CDBError("ADAGUC Server: STYLESHEET can only be used with one layer, got %zu", srvParam->requestedLayerNames.size());
      dErrorOccured = 1;
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
    } else if (srvParam->applyStyleSheet(srvParam->styleSheet) != 0) {
      CDBError("ADAGUC Server: Invalid STYLESHEET");
      dErrorOccured = 1;
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
    }
  }

  if (dFound_Service == 0) {
    CDBError("ADAGUC Server: Parameter SERVICE missing");
    dErrorOccured = 1;
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
  }
  if (dFound_Styles == 0) {
    srvParam->Styles = ("");
  }
  if (SERVICE == "WMS")
    srvParam->serviceType = SERVICE_WMS;
  else if (SERVICE == "WCS")
    srvParam->serviceType = SERVICE_WCS;
  else if (SERVICE == "METADATA")
    srvParam->serviceType = SERVICE_METADATA;
  else { // Service not recognised
    CDBError("ADAGUC Server: Parameter SERVICE invalid");
    dErrorOccured = 1;
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
  }

  if (dErrorOccured == 0 && srvParam->serviceType == SERVICE_WMS) {
    if (CREQUEST_DEBUG) {
      CDBDebug("Getting parameters for WMS service");
    }

    // Default is 1.3.0

    srvParam->OGCVersion = WMS_VERSION_1_3_0;

    if (dFound_Request == 0) {
      CDBError("ADAGUC Server: Parameter REQUEST missing");
      dErrorOccured = 1;
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
    } else {
      if (REQUEST == "GETCAPABILITIES")
        srvParam->requestType = REQUEST_WMS_GETCAPABILITIES;
      else if (REQUEST == "GETMAP")
        srvParam->requestType = REQUEST_WMS_GETMAP;
      else if (REQUEST == "GETHISTOGRAM")
        srvParam->requestType = REQUEST_WMS_GETHISTOGRAM;
      else if (REQUEST == "GETSCALEBAR")
        srvParam->requestType = REQUEST_WMS_GETSCALEBAR;
      else if (REQUEST == "GETFEATUREINFO")
        srvParam->requestType = REQUEST_WMS_GETFEATUREINFO;
      else if (REQUEST == "GETPOINTVALUE")
        srvParam->requestType = REQUEST_WMS_GETPOINTVALUE;
      else if (REQUEST == "GETTRAJECTORY") {
        // Trajectory shares feature-info output, but has its own spatial input.
        srvParam->requestType = REQUEST_WMS_GETFEATUREINFO;
        srvParam->isTrajectory = true;
      } else if (REQUEST == "GETLEGENDGRAPHIC")
        srvParam->requestType = REQUEST_WMS_GETLEGENDGRAPHIC;
      else if (REQUEST == "GETMETADATA")
        srvParam->requestType = REQUEST_WMS_GETMETADATA;
      else if (REQUEST == "GETREFERENCETIMES")
        srvParam->requestType = REQUEST_WMS_GETREFERENCETIMES;
      else {
        dErrorOccured = 1;
        setExceptionType(ServiceExceptionType::UnprocessableEntity);
        CDBError("ADAGUC Server: Parameter REQUEST invalid");
      }
    }

    // For getlegend graphic the parameter is style, not styles
    if (dFound_Style == 0) {
      srvParam->Style = ("");
    } else {
      // For getlegend graphic the parameter is style, not styles
      if (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {
        srvParam->Styles = srvParam->Style;
      }
    }

    setErrorMode(ServiceExceptionMode::ExceptionWMS_1_3_0);
    // Check the version
    if (dFound_Version != 0) {
      srvParam->OGCVersion = -1; // WMS_VERSION_1_1_1;
      if (Version == "1.0.0") srvParam->OGCVersion = WMS_VERSION_1_0_0;
      if (Version == "1.1.1") srvParam->OGCVersion = WMS_VERSION_1_1_1;
      if (Version == "1.3.0") srvParam->OGCVersion = WMS_VERSION_1_3_0;
      if (srvParam->OGCVersion == -1) {
        CDBError("Invalid version ('%s'): WMS 1.0.0, WMS 1.1.1 and WMS 1.3.0 are supported", Version.c_str());
        dErrorOccured = 1;
      }
    }
    // Set the exception response
    if (srvParam->OGCVersion == WMS_VERSION_1_0_0) {
      setErrorMode(ServiceExceptionMode::ExceptionPlainText);
      if (srvParam->requestType == REQUEST_WMS_GETMAP) setErrorMode(ServiceExceptionMode::ExceptionImage);
      if (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) setErrorMode(ServiceExceptionMode::ExceptionImage);
    }

    if (srvParam->OGCVersion == WMS_VERSION_1_1_1) {
      setErrorMode(ServiceExceptionMode::ExceptionWMS_1_1_1);
      // Check if default has been set for EXCEPTIONS
      if ((srvParam->requestType == REQUEST_WMS_GETMAP) || (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC)) {
        if ((dFound_Exceptions == 0) && (srvParam->cfg->WMS[0].WMSExceptions.size() > 0)) {
          if (srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue.empty() == false) {
            Exceptions = srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue;
            dFound_Exceptions = 1;
          }
        }
      }
    }

    if (srvParam->OGCVersion == WMS_VERSION_1_3_0) {
      setErrorMode(ServiceExceptionMode::ExceptionWMS_1_3_0);
      // Check if default has been set for EXCEPTIONS
      if ((srvParam->requestType == REQUEST_WMS_GETMAP) || (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC)) {
        if ((dFound_Exceptions == 0) && (srvParam->cfg->WMS[0].WMSExceptions.size() > 0)) {
          if (srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue.empty() == false) {
            Exceptions = srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue;
            dFound_Exceptions = 1;
            CDBDebug("Changing default to `%s' ", Exceptions.c_str());
          }
        }
      }

      if (srvParam->checkBBOXXYOrder(NULL) == true) {
        srvParam->geoParams.bbox = srvParam->geoParams.bbox.swapXY();
      }
    }

    if (dFound_Exceptions != 0) {
      if ((srvParam->requestType == REQUEST_WMS_GETMAP) || (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC)) {
        // Overrule found EXCEPTIONS with value of WMSExceptions.default if force is set and default is defined
        if (srvParam->cfg->WMS[0].WMSExceptions.size() > 0) {
          if ((srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue.empty() == false) && (srvParam->cfg->WMS[0].WMSExceptions[0].attr.force.empty() == false)) {
            if (srvParam->cfg->WMS[0].WMSExceptions[0].attr.force == "true") {
              Exceptions = srvParam->cfg->WMS[0].WMSExceptions[0].attr.defaultValue;
              CDBDebug("Overruling default Exceptions %s", Exceptions.c_str());
            }
          }
        }
      }

      if (Exceptions == "application/vnd.ogc.se_xml") {
        if (srvParam->OGCVersion == WMS_VERSION_1_1_1) setErrorMode(ServiceExceptionMode::ExceptionWMS_1_1_1);
      }
      if (Exceptions == "application/vnd.ogc.se_inimage") {
        setErrorMode(ServiceExceptionMode::ExceptionImage);
      }
      if (Exceptions == "application/vnd.ogc.se_blank") {
        setErrorMode(ServiceExceptionMode::ExceptionBlankImage);
      }
      if (Exceptions == "INIMAGE") {
        setErrorMode(ServiceExceptionMode::ExceptionImage);
      }
      if (Exceptions == "BLANK") {
        setErrorMode(ServiceExceptionMode::ExceptionBlankImage);
      }
      if (Exceptions == "XML") {
        if (srvParam->OGCVersion == WMS_VERSION_1_1_1) setErrorMode(ServiceExceptionMode::ExceptionWMS_1_1_1);
        if (srvParam->OGCVersion == WMS_VERSION_1_3_0) setErrorMode(ServiceExceptionMode::ExceptionWMS_1_3_0);
      }
    } else {
      // EXCEPTIONS not set in request
    }
  }

  if (dErrorOccured == 0) {
    if (CAutoResource::configure(srvParam, false) != 0) {
      CDBError("AutoResource failed");
      return 1;
    }
  }

  // WMS Service
  if (dErrorOccured == 0 && srvParam->serviceType == SERVICE_WMS) {
    if (srvParam->requestType == REQUEST_WMS_GETREFERENCETIMES) {
      int status = process_wms_getreferencetimes_request();
      if (status != 0) {
        CDBError("WMS GetReferenceTimes Request failed");
        return 1;
      }
      return 0;
    }
    if (srvParam->requestType == REQUEST_WMS_GETMAP || srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {
      if (dFound_Format == 0) {
        CDBError("ADAGUC Server: Parameter FORMAT missing");
        dErrorOccured = 1;
      } else {

        // Mapping
        std::string currentFormat = srvParam->Format;
        for (size_t j = 0; j < srvParam->cfg->WMS[0].WMSFormat.size(); j++) {
          if (currentFormat == srvParam->cfg->WMS[0].WMSFormat[j].attr.name) {
            if (srvParam->cfg->WMS[0].WMSFormat[j].attr.format.empty() == false) {
              srvParam->Format = (srvParam->cfg->WMS[0].WMSFormat[j].attr.format);
            }
            if (srvParam->cfg->WMS[0].WMSFormat[j].attr.quality.empty() == false) {
              srvParam->imageQuality = atoi(srvParam->cfg->WMS[0].WMSFormat[j].attr.quality.c_str());
            }
            break;
          }
        }

        // Set format
        std::string outputFormat = srvParam->Format;
        outputFormat = CT::toLowerCase(outputFormat);
        if (CT::indexOf(outputFormat, "webp") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEWEBP;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        } else if (CT::indexOf(outputFormat, "32") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEPNG32;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        } else if (CT::indexOf(outputFormat, "24") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEPNG24;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        } else if (CT::indexOf(outputFormat, "8bit_noalpha") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEPNG8_NOALPHA;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        } else if (CT::indexOf(outputFormat, "png8_noalpha") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEPNG8_NOALPHA;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        } else if (CT::indexOf(outputFormat, "8") > 0) {
          srvParam->imageFormat = IMAGEFORMAT_IMAGEPNG8;
          srvParam->imageMode = SERVERIMAGEMODE_RGBA;
        }
      }
    }

    if (dErrorOccured == 0 && (srvParam->requestType == REQUEST_WMS_GETMAP || srvParam->requestType == REQUEST_WMS_GETFEATUREINFO || srvParam->requestType == REQUEST_WMS_GETPOINTVALUE ||
                               srvParam->requestType == REQUEST_WMS_GETHISTOGRAM

                               )) {

      if (srvParam->requestType == REQUEST_WMS_GETFEATUREINFO || srvParam->requestType == REQUEST_WMS_GETPOINTVALUE || srvParam->requestType == REQUEST_WMS_GETHISTOGRAM) {
        int status = checkDataRestriction();
        if ((status & ALLOW_GFI) == false) {
          CDBError("ADAGUC Server: This layer is not queryable.");
          return 1;
        }
      }
      // Check if styles is defined for WMS 1.1.1
      if (dFound_Styles == 0 && srvParam->requestType == REQUEST_WMS_GETMAP) {
        if (srvParam->OGCVersion == WMS_VERSION_1_1_1) {
          // TODO Google Earth does not provide this! Disabled this check for the moment.
        }
      }

      if (srvParam->isTrajectory) {
        if (srvParam->InfoFormat != "application/json") {
          CDBError("GetTrajectory requires INFO_FORMAT=application/json");
          setExceptionType(ServiceExceptionType::UnprocessableEntity);
          return 1;
        }
        // Python validates WKT and geographic bounds; here we only decode safe coordinate pairs.
        const auto fields = CT::split(trajectoryCoords, ",");
        try {
          if (fields.size() < 4 || fields.size() > 2000 || fields.size() % 2 != 0) throw std::invalid_argument("Invalid coordinate count");
          for (size_t i = 0; i < fields.size(); i += 2) {
            const double x = std::stod(fields[i]), y = std::stod(fields[i + 1]);
            if (!std::isfinite(x) || !std::isfinite(y)) throw std::invalid_argument("Invalid coordinate pair");
            srvParam->trajectoryCoords.emplace_back(x, y);
          }
        } catch (const std::exception &) {
          CDBError("Trajectory COORDS must contain 2 to 1000 finite longitude/latitude pairs: x,y,x,y,...");
          setExceptionType(ServiceExceptionType::UnprocessableEntity);
          return 1;
        }
        // The writer still needs an image context. Sampling uses COORDS, never this extent.
        srvParam->dFound_BBOX = dFound_WMSLAYERS = dFound_Width = dFound_Height = 1;
        srvParam->geoParams.bbox.left = srvParam->geoParams.bbox.right = 0;
        srvParam->geoParams.bbox.bottom = srvParam->geoParams.bbox.top = 0;
        srvParam->geoParams.width = srvParam->geoParams.height = 1;
        srvParam->dX = srvParam->dY = -1;
      }

      if (srvParam->requestType == REQUEST_WMS_GETPOINTVALUE) {
        /*
         * Maps REQUEST_WMS_GETPOINTVALUE to REQUEST_WMS_GETFEATUREINFO
         * SERVICE=WMS&REQUEST=GetPointValue&VERSION=1.1.1&SRS=EPSG%3A4326&QUERY_LAYERS=PMSL_sfc_0&X=3.74&Y=52.34&INFO_FORMAT=text/html&time=2011-08-18T09:00:00Z/2011-08-18T18:00:00Z&DIM_sfc_snow=0
         *
         */

        srvParam->dFound_BBOX = 1;
        dFound_WMSLAYERS = 1;
        dFound_Width = 1;
        dFound_Height = 1;
        srvParam->geoParams.bbox.left = srvParam->dX;
        srvParam->geoParams.bbox.bottom = srvParam->dY;
        srvParam->geoParams.bbox.right = srvParam->geoParams.bbox.left;
        srvParam->geoParams.bbox.top = srvParam->geoParams.bbox.bottom;
        srvParam->geoParams.width = 1;
        srvParam->geoParams.height = 1;
        srvParam->dX = -1;
        srvParam->dY = -1;
        srvParam->requestType = REQUEST_WMS_GETFEATUREINFO;
      }

      if (srvParam->dFound_BBOX == 0) {
        /*
         * TODO enable strict WMS. If bbox is not given, ADAGUC calculates the best fit bbox itself, handy for preview
         * images!!!
         */
      }

      if (dFound_Width == 0 && dFound_Height == 0) {
        CDBError("ADAGUC Server: Parameter WIDTH or HEIGHT missing");
        dErrorOccured = 1;
      }

      if (dFound_Width == 0) {
        if (srvParam->geoParams.bbox.right != srvParam->geoParams.bbox.left) {
          float r = fabs(srvParam->geoParams.bbox.top - srvParam->geoParams.bbox.bottom) / fabs(srvParam->geoParams.bbox.right - srvParam->geoParams.bbox.left);
          srvParam->geoParams.width = int(float(srvParam->geoParams.height) / r);
          if (srvParam->geoParams.width > MAX_IMAGE_WIDTH) {
            srvParam->geoParams.width = srvParam->geoParams.height;
          }
        } else {
          srvParam->geoParams.width = srvParam->geoParams.height;
        }
      }

      if (dFound_Height == 0) {
        if (srvParam->geoParams.bbox.right != srvParam->geoParams.bbox.left) {
          float r = fabs(srvParam->geoParams.bbox.top - srvParam->geoParams.bbox.bottom) / fabs(srvParam->geoParams.bbox.right - srvParam->geoParams.bbox.left);
          CDBDebug("NNOX = %f, %f, %f, %f", srvParam->geoParams.bbox.left, srvParam->geoParams.bbox.bottom, srvParam->geoParams.bbox.right, srvParam->geoParams.bbox.top);
          CDBDebug("R = %f", r);
          srvParam->geoParams.height = int(float(srvParam->geoParams.width) * r);
          if (srvParam->geoParams.height > MAX_IMAGE_HEIGHT) {
            srvParam->geoParams.height = srvParam->geoParams.width;
          }
        } else {
          srvParam->geoParams.height = srvParam->geoParams.width;
        }
      }

      if (srvParam->geoParams.width < 0) srvParam->geoParams.width = 1;
      if (srvParam->geoParams.height < 0) srvParam->geoParams.height = 1;

      // When error is image, utilize full image size
      setErrorImageSize(srvParam->geoParams.width, srvParam->geoParams.height, srvParam->imageFormat, srvParam->Transparent);

      if (srvParam->OGCVersion == WMS_VERSION_1_0_0 || srvParam->OGCVersion == WMS_VERSION_1_1_1) {
        if (dFound_SRS == 0) {
          CDBError("ADAGUC Server: Parameter SRS missing");
          dErrorOccured = 1;
        }
      }

      if (srvParam->OGCVersion == WMS_VERSION_1_3_0) {
        if (dFound_CRS == 0) {
          CDBError("ADAGUC Server: Parameter CRS missing");
          dErrorOccured = 1;
        }
      }

      if (dFound_WMSLAYERS == 0) {
        CDBError("ADAGUC Server: Parameter LAYERS missing");
        dErrorOccured = 1;
      }
      if (dErrorOccured == 0) {
        if (srvParam->requestType == REQUEST_WMS_GETMAP) {
          int status = process_wms_getmap_request();
          if (status != 0) {
            CDBError("WMS GetMap Request failed");
            return 1;
          }
          return 0;
        }

        if (srvParam->requestType == REQUEST_WMS_GETHISTOGRAM) {
          int status = process_wms_gethistogram_request();
          if (status != 0) {
            CDBError("WMS GetMap Request failed");
            return 1;
          }
          return 0;
        }

        if (srvParam->requestType == REQUEST_WMS_GETFEATUREINFO) {
          if (!srvParam->isTrajectory && (srvParam->OGCVersion == WMS_VERSION_1_0_0 || srvParam->OGCVersion == WMS_VERSION_1_1_1)) {
            if (dFound_X == 0) {
              CDBError("ADAGUC Server: Parameter X missing");
              dErrorOccured = 1;
            }
            if (dFound_Y == 0) {
              CDBError("ADAGUC Server: Parameter Y missing");
              dErrorOccured = 1;
            }
          }

          if (!srvParam->isTrajectory && srvParam->OGCVersion == WMS_VERSION_1_3_0) {
            if (dFound_I == 0 && dFound_X == 0) {
              CDBError("ADAGUC Server: Parameter I or X missing");
              dErrorOccured = 1;
            }
            if (dFound_J == 0 && dFound_Y == 0) {
              CDBError("ADAGUC Server: Parameter J or Y missing");
              dErrorOccured = 1;
            }
          }

          int status = process_wms_getfeatureinfo_request();
          if (status != 0) {
            if (status != 2) {
              CDBError("WMS GetFeatureInfo Request failed, status=%d", status);
            }
            return 1;
          }
          return 0;
        }
      }
    }

    // WMS GETSCALEBAR
    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WMS_GETSCALEBAR) {

      CDrawImage drawImage;

      drawImage.enableTransparency(true);

      // Set font location
      if (srvParam->cfg->WMS[0].ContourFont.size() != 0) {
        if (srvParam->cfg->WMS[0].ContourFont[0].attr.location.empty() == false) {
          drawImage.setTTFFontLocation(srvParam->cfg->WMS[0].ContourFont[0].attr.location);
          if (srvParam->cfg->WMS[0].ContourFont[0].attr.size.empty() == false) {
            std::string fontSize = "7"; // srvParam->cfg->WMS[0]->ContourFont[0]->attr.size.c_str();
            drawImage.setTTFFontSize(atof(fontSize.c_str()));
          }
        } else {
          CDBError("In <Font>, attribute \"location\" missing");
          return 1;
        }
      }
      drawImage.createImage(300, 30);
      try {
        CCreateScaleBar::createScaleBar(&drawImage, srvParam->geoParams, 1);
      } catch (int e) {
        CDBError("Exception %d", e);
        return 1;
      }
      drawImage.crop(1);
      auto cacheControl = srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_FULLYCACHEABLE);
      printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
      drawImage.printImagePng8(true);
      return 0;
    }

    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {
      if (dFound_WMSLAYERS == 0) {
        CDBError("ADAGUC Server: Parameter LAYER missing");
        dErrorOccured = 1;
      }
      if (dErrorOccured == 0) {
        int status = process_wms_getlegendgraphic_request();
        if (status != 0) {
          CDBError("WMS GetLegendGraphic Request failed");
          return 1;
        }
        return 0;
      }
    }

    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WMS_GETCAPABILITIES) {
      int status = process_wms_getcap_request();
      if (status != 0) {
        CDBError("GetCapabilities failed");
      }
      return status;
    }
    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WMS_GETMETADATA) {
      int status = checkDataRestriction();
      if ((status & ALLOW_METADATA) == false) {
        CDBError("ADAGUC Server: GetMetaData is restricted");
        return 1;
      }

      if (srvParam->Format == ("application/json")) {
        // GetMetadata for specific dataset and layer
        json result;
        setErrorMode(ServiceExceptionMode::ExceptionJSON);

        traceTimingsSpanStart(TraceTimingType::GETMETADATAJSONREQ);
        ServiceExceptionType status = getLayerMetadataAsJson(srvParam, result);
        traceTimingsSpanEnd(TraceTimingType::GETMETADATAJSONREQ);
        if (status != ServiceExceptionType::OK) {
          setExceptionType(status);
          return status;
        }
        auto headers = srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE);
        printf("%s%s%c%c\n", "Content-Type: application/json", headers.c_str(), 13, 10);
        printf("%s", result.dump().c_str());
        return status;
      }

      if (dFound_WMSLAYERS == 0) {
        CDBError("ADAGUC Server: Parameter LAYER missing");
        dErrorOccured = 1;
      }
      if (dFound_Format == 0) {
        CDBError("ADAGUC Server: Parameter FORMAT missing");
        dErrorOccured = 1;
      }
      if (dErrorOccured == 0) {
        int status = process_wms_getmetadata_request();
        if (status != 0) {
          CDBError("WMS GetMetaData Request failed");
          return 1;
        }
      }
      return 0;
    }
  }

  if (dErrorOccured == 0 && srvParam->serviceType == SERVICE_WCS) {
    srvParam->OGCVersion = WCS_VERSION_1_0;
    int status = checkDataRestriction();
    if ((status & ALLOW_WCS) == false) {
      CDBError("ADAGUC Server: WCS Service is disabled.");
      return 1;
    }
    if (dFound_Request == 0) {
      dErrorOccured = 1;
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
      CDBError("ADAGUC Server: Parameter REQUEST missing");
      return 1;
    } else {
      if (REQUEST == "GETCAPABILITIES")
        srvParam->requestType = REQUEST_WCS_GETCAPABILITIES;
      else if (REQUEST == "DESCRIBECOVERAGE")
        srvParam->requestType = REQUEST_WCS_DESCRIBECOVERAGE;
      else if (REQUEST == "GETCOVERAGE")
        srvParam->requestType = REQUEST_WCS_GETCOVERAGE;
      else {
        dErrorOccured = 1;
        setExceptionType(ServiceExceptionType::UnprocessableEntity);
        CDBError("ADAGUC Server: Parameter REQUEST invalid");
        return 1;
      }
    }

    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WCS_DESCRIBECOVERAGE) {
      if (dErrorOccured == 0) {
        int status = process_wcs_describecov_request();
        if (status != 0) {
          CDBError("WCS DescribeCoverage Request failed");
        }
      }
      return 0;
    }
    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WCS_GETCOVERAGE) {

      if (dFound_Width == 0 && dFound_Height == 0 && dFound_RESX == 0 && dFound_RESY == 0 && srvParam->dFound_BBOX == 0 && dFound_CRS == 0)
        srvParam->WCS_GoNative = 1;
      else {
        if (dFound_CRS == 1 && dFound_RESPONSE_CRS == 1) {
          std::string CRS = srvParam->responceCrs;
          std::string RESPONSE_CRS = srvParam->geoParams.crs;
          srvParam->geoParams.crs = CRS;
          srvParam->responceCrs = RESPONSE_CRS;
        } else {
          srvParam->responceCrs = srvParam->geoParams.crs;
        }
        srvParam->WCS_GoNative = 0;
        if (srvParam->dFound_BBOX == 0) {
          CDBError("ADAGUC Server: Parameter BBOX missing");
          dErrorOccured = 1;
        }
        if (dFound_CRS == 0) {
          CDBError("ADAGUC Server: Parameter CRS missing");
          dErrorOccured = 1;
        }
        if (dFound_Format == 0) {
          CDBError("ADAGUC Server: Parameter FORMAT missing");
          dErrorOccured = 1;
        }
        if (dFound_WCSCOVERAGE == 0) {
          CDBError("ADAGUC Server: Parameter COVERAGE missing");
          dErrorOccured = 1;
        }
      }

      if (dErrorOccured == 0) {
        int status = process_wcs_getcoverage_request();
        if (status != 0) {
          CDBError("WCS GetCoverage Request failed");
          return 1;
        }
      }
      if (dErrorOccured != 0) {
        return 1;
      }
      return 0;
    }
    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_WCS_GETCAPABILITIES) {
      return process_wcs_getcap_request();
    }
  }

  if (dErrorOccured == 0 && srvParam->serviceType == SERVICE_METADATA) {
    if (REQUEST == "GETMETADATA") srvParam->requestType = REQUEST_METADATA_GETMETADATA;
    if (srvParam->autoResourceLocation.empty()) {
      CDBError("No source defined for metadata request");
      dErrorOccured = 1;
    }
    if (dErrorOccured == 0 && srvParam->requestType == REQUEST_METADATA_GETMETADATA) {
      return CHandleMetadata().process(srvParam);
    }
  }

  // An error occured, stopping..
  if (dErrorOccured == 1) {
    return 1;
  }
  if (srvParam->serviceType == SERVICE_WCS) {
    CDBError("ADAGUC Server: Invalid value for request. Supported requests are: getcapabilities, describecoverage and "
             "getcoverage");
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  } else if (srvParam->serviceType == SERVICE_WMS) {
    CDBError("ADAGUC Server: Invalid value for request. Supported requests are: getcapabilities, getmap, gethistogram, "
             "getfeatureinfo, getpointvalue, getmetadata, getReferencetimes, getstyles and getlegendgraphic");
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  } else {
    CDBError("ADAGUC Server: Unknown service");
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  }
  StopWatch_Measure("End of query string");

  return 0;
}

int CRequest::updatedb(std::string tailPath, std::string layerPathToScan, int scanFlags, std::string layerName) {
  int errorHasOccured = 0;
  int status = 0;
  // Fill in all data sources from the configuration object
  size_t numberOfLayers = srvParam->cfg->Layer.size();

  for (size_t layerNo = 0; layerNo < numberOfLayers; layerNo++) {
    if (!layerPathToScan.empty()) {
      if (!checkIfFileMatchesLayer(layerPathToScan, &srvParam->cfg->Layer[layerNo])) {
        continue;
      }
    }
    CDataSource *dataSource = new CDataSource();
    auto *cfgLayer = &srvParam->cfg->Layer[layerNo];
    if (dataSource->setCFGLayer(srvParam, cfgLayer, layerNo) != 0) {
      delete dataSource;
      return 1;
    }
    if (!layerName.empty()) {
      if (cfgLayer->Name.size() == 1) {
        std::string simpleLayerName = cfgLayer->Name[0].elementValue;
        if (layerName == simpleLayerName) {
          dataSources.push_back(dataSource);
        }
      }
    } else {
      dataSources.push_back(dataSource);
    }
  }

  if (dataSources.size() == 0) {
    if (!layerPathToScan.empty()) {
      CDBWarning("The specified file %s did not match to any of the layers", layerPathToScan.c_str());
    } else {
      CDBWarning("No layers found");
    }
  }
  srvParam->requestType = REQUEST_UPDATEDB;

  for (size_t j = 0; j < dataSources.size(); j++) {
    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeDataBase || dataSources[j]->dLayerType == CConfigReaderLayerTypeBaseLayer) {
      if (scanFlags & CDBFILESCANNER_UPDATEDB) {
        status = CDBFileScanner::updatedb(dataSources[j], tailPath, layerPathToScan, scanFlags);
      }
      if (scanFlags & CDBFILESCANNER_CREATETILES) {
        status = CCreateTiles::createTiles(dataSources[j], scanFlags);
      }
      if (status != CDBFILESCANNER_RETURN_FILEDOESNOTMATCH && status != 0) {
        CDBError("Could not update db for: %s", dataSources[j]->cfgLayer->Name[0].elementValue.c_str());
        errorHasOccured++;
      }
    }
    // We need to populate the metadata to be able to use EDR with live update datasets
    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeLiveUpdate) {
      status = CDBFileScanner::updatedb(dataSources[j], tailPath, layerPathToScan, scanFlags);
    }
  }

  // Layers with a Dimension configured as aslayers are advertised as one layer per dimension value: store the metadata of those layers.
  if ((scanFlags & CDBFILESCANNER_UPDATEDB) && !srvParam->datasetLocation.empty()) {
    for (auto *dataSource: dataSources) {
      if (!layerHasDimensionAsLayers(*dataSource->cfgLayer)) continue;
      for (auto &generatedLayer: makeLayersForDimensionValues(srvParam, *dataSource->cfgLayer)) {
        if (generatedLayer.attr.hidden == "true") continue;
        CDataSource generatedDataSource;
        if (generatedDataSource.setCFGLayer(srvParam, &generatedLayer, -1) != 0 || updateMetaDataTable(&generatedDataSource) != 0) {
          CDBError("Unable to update the metadata for layer %s", makeUniqueLayerName(&generatedLayer).c_str());
          errorHasOccured++;
        }
      }
    }
  }
  if (errorHasOccured) {
    CDBDebug("***** Finished DB Update with %d errors *****", errorHasOccured);
  } else {
    CDBDebug("***** Finished DB Update *****");
  }
  // TODO: 2024-09-20: Probably not the right place to clear these
  CDFObjectStore::getCDFObjectStore()->clear();
  CConvertGeoJSON::clearFeatureStore();
  CDFStore::clear();

  return errorHasOccured > 0;
}

void *CImageDataWriter_addData(void *arg) {
  CImageDataWriter_addData_args *imgdwArg = (CImageDataWriter_addData_args *)arg;
  imgdwArg->status = imgdwArg->imageDataWriter->addData(imgdwArg->dataSources);
  imgdwArg->finished = true;
  imgdwArg->running = false;
  return NULL;
}

void CRequest::autoDetectBBOX() {
  if (srvParam->requestType == REQUEST_WMS_GETMAP && srvParam->dFound_BBOX == 0) {
    int found;
    f8box bbox;
    std::tie(found, bbox) = findBBoxForDataSource(dataSources);
    if (found == 0) {
      srvParam->geoParams.bbox = bbox;
      srvParam->dFound_BBOX = 1;
    }
  }
}

int CRequest::determineTypesForDataSources() {
  for (size_t j = 0; j < dataSources.size(); j++) {

    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeUnknown) {
      CDBError("Unknow layer type");
      return 0;
    }

    /***************************/
    /* Type = Database layer   */
    /***************************/
    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeDataBase || dataSources[j]->dLayerType == CConfigReaderLayerTypeBaseLayer) {

      if (dataSources[j]->cfgLayer->Dimension.size() == 0) {

        if (CAutoConfigure::autoConfigureDimensions(dataSources[j]) != 0) {
          CDBError("Unable to configure dimensions automatically");
          return 1;
        }
      }
      if (dataSources[j]->cfgLayer->Dimension.size() != 0) {
        try {
          if (setDimValuesForDataSource(dataSources[j], srvParam) != 0) {
            CDBError("Error in setDimValuesForDataSource: Unable to find data for layer %s", dataSources[j]->layerName.c_str());
            return 1;
          }
        } catch (ServiceExceptionType e) {
          CDBError("Exception in setDimValuesForDataSource for layer %s with ServiceExceptionType=%s", dataSources[j]->layerName.c_str(), getExceptionCodeText(e).c_str());
          setExceptionType(e);
          return 1;
        }
      } else {
        CDBDebug("Layer has no dims");
        // This layer has no dimensions, but we need to add one timestep with data in order to make the next code work.

        std::vector<std::string> fileList;
        try {
          fileList = CDBFileScanner::searchFileNames(dataSources[j]->cfgLayer->FilePath[0].elementValue.c_str(), dataSources[j]->cfgLayer->FilePath[0].attr.filter, NULL);
        } catch (int linenr) {
          CDBError("Could not find any filename");
          return 1;
        }

        if (fileList.size() == 0) {
          CDBError("fileList.size()==0");
          return 1;
        }

        CDBDebug("Addstep");
        dataSources[j]->addStep(fileList[0]);
      }
    }

    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeGraticule) {
      // This layer has no dimensions, but we need to add one timestep with data in order to make the next code work.
      CDBDebug("Addstep");
      dataSources[j]->addStep("");
    }
    if (dataSources[j]->dLayerType == CConfigReaderLayerTypeLiveUpdate) {
      // This layer has no dimensions, but we need to add one timestep with data in order to make the next code work.
      layerTypeLiveUpdateConfigureDimensionsInDataSource(dataSources[j]);
    }
  }
  return 0;
}

int CRequest::addDataSources(CServerConfig::XMLE_Layer *cfgLayer, int layerIndex) {

  CDataSource *dataSource = new CDataSource();
  dataSources.push_back(dataSource);
  if (dataSource->setCFGLayer(srvParam, cfgLayer, layerIndex) != 0) {
    return 1;
  }
  if (srvParam->requestType != REQUEST_WMS_GETMAP) {
    return 0;
  }

  // Check if layer has an additional layer
  for (size_t additionalLayerNr = 0; additionalLayerNr < cfgLayer->AdditionalLayer.size(); additionalLayerNr++) {
    CServerConfig::XMLE_AdditionalLayer *additionalLayer = &cfgLayer->AdditionalLayer[additionalLayerNr];
    bool replacePreviousDataSource = false;
    bool replaceAllDataSource = false;

    if (additionalLayer->attr.replace == "true" || additionalLayer->attr.replace == "previous") {
      replacePreviousDataSource = true;
    }
    if (additionalLayer->attr.replace == ("all")) {
      replaceAllDataSource = true;
    }

    std::string additionalLayerName = additionalLayer->elementValue;
    size_t additionalLayerNo = 0;
    for (additionalLayerNo = 0; additionalLayerNo < srvParam->cfg->Layer.size(); additionalLayerNo++) {
      std::string additional = makeUniqueLayerName(&srvParam->cfg->Layer[additionalLayerNo]);
      if (additionalLayerName == (additional)) {
        CDataSource *additionalDataSource = new CDataSource();
        if (additionalDataSource->setCFGLayer(srvParam, &srvParam->cfg->Layer[additionalLayerNo], layerIndex) != 0) {
          delete additionalDataSource;
          return 1;
        }

        /* Configure the Dimensions object if not set. */
        if (additionalDataSource->cfgLayer->Dimension.size() == 0) {
          if (CAutoConfigure::autoConfigureDimensions(additionalDataSource) != 0) {
            CDBError("additionalDataSource: : setCFGLayer::Unable to configure dimensions automatically");
          }
        }

        /* Set the dims based on server parameters */
        try {
          CRequest::fillDimValuesForDataSource(additionalDataSource, additionalDataSource->srvParams);
        } catch (ServiceStatusCode e) {
          CDBError("additionalDataSource: Exception in setDimValuesForDataSource");
          return 1;
        }
        bool add = true;

        CDataSource checkForData = *additionalDataSource;
        // The copy must not free the statistics of the original
        checkForData.statistics = nullptr;

        try {
          if (setDimValuesForDataSource(&checkForData, srvParam) != 0) {
            CDBDebug("setDimValuesForDataSource for additionallayer %s failed", additionalLayerName.c_str());
            add = false;
          }
        } catch (ServiceStatusCode e) {
          CDBDebug("setDimValuesForDataSource for additionallayer %s failed", additionalLayerName.c_str());
          add = false;
        }

        if (add) {
          if (replaceAllDataSource) {
            for (size_t j = 0; j < dataSources.size(); j++) {
              delete dataSources[j];
            }
            dataSources.clear();
          } else {
            if (replacePreviousDataSource) {
              if (dataSources.size() > 0) {
                delete dataSources.back();
                dataSources.pop_back();
              }
            }
          }
          if (additionalLayer->attr.style.empty() == false) {
            additionalDataSource->setStyle(additionalLayer->attr.style.c_str());
          } else {
            additionalDataSource->setStyle("default");
          }
          dataSources.push_back(additionalDataSource);
        } else {
          delete additionalDataSource;
        }

        break;
      }
    } /* End of looping additionallayers */
  }
  return 0;
}

int CRequest::handleGetMapRequest(CDataSource *firstDataSource) {
  int status = 0;
  if (srvParam->requestType == REQUEST_WMS_GETMAP) {

    CImageDataWriter imageDataWriter;

    /**
      We want like give priority to our own internal layers, instead to external cascaded layers. This is because
      our internal layers have an exact customized legend, and we would like to use this always.
    */

    bool imageDataWriterIsInitialized = false;
    int dataSourceToUse = 0;
    for (size_t d = 0; d < dataSources.size() && imageDataWriterIsInitialized == false; d++) {
      if (dataSources[d]->dLayerType != CConfigReaderLayerTypeGraticule) {
        status = imageDataWriter.init(srvParam, dataSources[d], dataSources[d]->getNumTimeSteps());
        if (status != 0) throw(__LINE__);
        imageDataWriterIsInitialized = true;
        dataSourceToUse = d;
      }
    }

    // There are only cascaded layers, so we intialize the imagedatawriter with this the first layer.
    if (imageDataWriterIsInitialized == false) {
      status = imageDataWriter.init(srvParam, dataSources[0], dataSources[0]->getNumTimeSteps());
      if (status != 0) throw(__LINE__);
      dataSourceToUse = 0;
      imageDataWriterIsInitialized = true;
    }

    bool useThreading = false;
    int numThreads = 4;
    if (dataSources[dataSourceToUse]->cfgLayer->TileSettings.size() == 1) {
      if (dataSources[dataSourceToUse]->cfgLayer->TileSettings[0].attr.threads.empty() == false) {
        numThreads = atoi(dataSources[dataSourceToUse]->cfgLayer->TileSettings[0].attr.threads.c_str());
        if (numThreads <= 1) {
          useThreading = false;
        } else {
          useThreading = true;
        }
      }
    }
    StopWatch_Measure("Start imagewarper");
    if (useThreading) {
      size_t numTimeSteps = (size_t)dataSources[dataSourceToUse]->getNumTimeSteps();

      int errcode;
      std::vector<pthread_t> threads(numThreads);
      std::vector<pthread_t> threadHandles(numThreads);
      std::vector<CImageDataWriter_addData_args> args(numThreads);

      for (int worker = 0; worker < numThreads; worker++) {

        for (size_t d = 0; d < dataSources.size(); d++) {
          args[worker].dataSources.push_back(dataSources[d]->clone());
          ;
        }
        args[worker].imageDataWriter = &imageDataWriter;
        args[worker].finished = false;
        args[worker].running = false;
        args[worker].used = false;
      }

      for (size_t k = 0; k < numTimeSteps; k = k + 1) {

        if (firstDataSource->dLayerType == CConfigReaderLayerTypeDataBase || firstDataSource->dLayerType == CConfigReaderLayerTypeGraticule ||
            firstDataSource->dLayerType == CConfigReaderLayerTypeBaseLayer) {
          bool OK = false;
          while (OK == false) {
            for (int worker = 0; worker < numThreads && OK == false; worker++) {
              if (args[worker].running == false) {
                args[worker].running = true;
                args[worker].used = true;

                args[worker].dataSources[dataSourceToUse]->setTimeStep(k);
                for (size_t d = 0; d < args[worker].dataSources.size(); d++) {
                  args[worker].dataSources[d]->threadNr = worker;
                }

                errcode = pthread_create(&threads[worker], NULL, CImageDataWriter_addData, &args[worker]);
                if (errcode) {
                  CDBError("pthread_create");
                  return 1;
                }

                StopWatch_Measure("Started thread %d for timestep %d", worker, k);
                OK = true;
                break;
              }
            }
            if (OK == false) {
              usleep(1000);
            }
          }
        }
      }
      StopWatch_Measure("All submitted");
      for (int worker = 0; worker < numThreads; worker++) {
        if (args[worker].used) {
          args[worker].used = false;
          errcode = pthread_join(threads[worker], (void **)&status);
          if (errcode) {
            CDBError("pthread_join");
            return 1;
          }
        }
      }
      StopWatch_Measure("All done");
      for (int worker = 0; worker < numThreads; worker++) {
        for (size_t j = 0; j < args[worker].dataSources.size(); j++) {
          delete args[worker].dataSources[j];
        }
        args[worker].dataSources.clear();
      }
      StopWatch_Measure("All deleted");
    } else {
      /*Standard non threading functionality */
      for (size_t k = 0; k < (size_t)dataSources[dataSourceToUse]->getNumTimeSteps(); k++) {
        for (size_t d = 0; d < dataSources.size(); d++) {
          dataSources[d]->setTimeStep(k);
        }
        if (firstDataSource->dLayerType == CConfigReaderLayerTypeDataBase || firstDataSource->dLayerType == CConfigReaderLayerTypeGraticule ||
            firstDataSource->dLayerType == CConfigReaderLayerTypeBaseLayer) {

          status = imageDataWriter.addData(dataSources);
          if (status != 0) {
            /**
             * Adding data failed:
             * Do not ruin an animation if one timestep fails to load.
             * If there is a single time step then throw an exception otherwise continue.
             */
            if (dataSources[dataSourceToUse]->getNumTimeSteps() == 1) {
              // Not an animation, so throw an exception
              CDBError("Unable to convert datasource %s to image", firstDataSource->layerName.c_str());
              throw(__LINE__);
            } else {
              // This is an animation, report an error and continue with adding images.
              CDBError("Unable to load datasource %s at line %d", dObjgetVariableName(*dataSources[dataSourceToUse]->getDataObject(0)).c_str(), __LINE__);
            }
          }
        }
        if (dataSources[dataSourceToUse]->getNumTimeSteps() > 1 && dataSources[dataSourceToUse]->queryBBOX == false) {
          // Print the animation data into the image
          imageDataWriter.setDate(CT::printf("%s UTC", dataSources[dataSourceToUse]->getDimensionValueForNameAndStep("time", k).c_str()));
        }
      }
    }
    StopWatch_Measure("Finished imagewarper");

    CColor textBGColor = CColor(255, 255, 255, 0); /* TODO: 2021-01-12, Maarten Plieger: Should make the text background configurable */

    double scaling = dataSources[dataSourceToUse]->getScaling();
    int textY = (int)(scaling * 6);
    if (srvParam->mapTitle.length() > 0) {
      if (srvParam->cfg->WMS[0].TitleFont.size() > 0) {
        float fontSize = atof(srvParam->cfg->WMS[0].TitleFont[0].attr.size.c_str());
        /* Check if scaling in relation to a reference width/height is needed */
        fontSize = fontSize * scaling;
        textY += int(fontSize);
        textY += imageDataWriter.drawImage.drawTextArea((int)(scaling * 6), textY, srvParam->cfg->WMS[0].TitleFont[0].attr.location.c_str(), fontSize, 0, srvParam->mapTitle.c_str(),
                                                        CColor(0, 0, 0, 255), textBGColor);
      }
    }
    if (srvParam->mapSubTitle.length() > 0) {
      if (srvParam->cfg->WMS[0].SubTitleFont.size() > 0) {
        float fontSize = atof(srvParam->cfg->WMS[0].SubTitleFont[0].attr.size.c_str());
        fontSize = fontSize * scaling;
        textY += imageDataWriter.drawImage.drawTextArea((int)(scaling * 6), textY, srvParam->cfg->WMS[0].SubTitleFont[0].attr.location.c_str(), fontSize, 0, srvParam->mapSubTitle.c_str(),
                                                        CColor(0, 0, 0, 255), textBGColor);
      }
    }

    if (srvParam->showDimensionsInImage) {
      textY += 4 * (int)scaling;
      CDataSource *dataSource = dataSources[dataSourceToUse];
      size_t nDims = dataSource->requiredDims.size();

      for (size_t d = 0; d < nDims; d++) {
        std::string message;
        float fontSize = atof(srvParam->cfg->WMS[0].DimensionFont[0].attr.size.c_str());
        fontSize = fontSize * scaling;
        textY += int(fontSize * 1.2);
        message = CT::printf("%s: %s", dataSource->requiredDims[d].name.c_str(), dataSource->requiredDims[d].value.c_str());
        imageDataWriter.drawImage.drawText(6, textY, srvParam->cfg->WMS[0].DimensionFont[0].attr.location.c_str(), fontSize, 0, message.c_str(), CColor(0, 0, 0, 255), textBGColor);
        textY += 4 * (int)scaling;
      }
    }

    if (srvParam->showLegendInImage != "false" && !srvParam->showLegendInImage.empty()) {
      // Draw legend
      bool drawAllLegends = srvParam->showLegendInImage == "true";

      /* List of specified legends */
      std::vector<std::string> legendLayerList = CT::split(srvParam->showLegendInImage, ",");

      int legendOffsetX = 0;
      for (size_t d = 0; d < dataSources.size(); d++) {
        if (dataSources[d]->dLayerType != CConfigReaderLayerTypeGraticule) {
          bool drawThisLegend = false;

          if (!drawAllLegends) {
            for (size_t li = 0; li < legendLayerList.size(); li++) {
              CDBDebug("Comparing [%s] == [%s]", dataSources[d]->layerName.c_str(), legendLayerList[li].c_str());
              if (CT::toLowerCase(dataSources[d]->layerName) == legendLayerList[li]) {
                drawThisLegend = true;
              }
            }
          } else {
            if (dataSources[d]->cfgLayer->attr.hidden != "true") {
              drawThisLegend = true;
            }
          }
          if (drawThisLegend) {
            /* Draw the legend */
            int padding = 4;
            int minimumLegendWidth = 100;
            CDrawImage legendImage;
            int legendWidth = LEGEND_WIDTH * scaling;
            if (legendWidth < minimumLegendWidth) legendWidth = minimumLegendWidth;
            imageDataWriter.drawImage.enableTransparency(true);
            legendImage.createImage(&imageDataWriter.drawImage, legendWidth, (imageDataWriter.drawImage.geoParams.height / 3) - padding * 2 + 2);

            CStyleConfiguration *styleConfiguration = dataSources[d]->getStyle();
            if (styleConfiguration != NULL && styleConfiguration->legendIndex != -1) {
              styleConfiguration->createPalette(&srvParam->cfg->Legend[styleConfiguration->legendIndex]);
            }

            status = imageDataWriter.createLegend(dataSources[d], &legendImage);
            if (status != 0) throw(__LINE__);
            int posX = imageDataWriter.drawImage.geoParams.width - (legendImage.geoParams.width + padding) - legendOffsetX;
            int posY = imageDataWriter.drawImage.geoParams.height - (legendImage.geoParams.height + padding * scaling);
            imageDataWriter.drawImage.draw(posX, posY, 0, 0, &legendImage);
            legendOffsetX += legendImage.geoParams.width + padding;
          }
        }
      }
    }

    if (srvParam->showScaleBarInImage) {
      // Draw legend

      int padding = 4;

      CDrawImage scaleBarImage;

      imageDataWriter.drawImage.enableTransparency(true);

      scaleBarImage.createImage(&imageDataWriter.drawImage, 200 * scaling, 30 * scaling);

      status = imageDataWriter.createScaleBar(dataSources[0]->srvParams->geoParams, &scaleBarImage, scaling);
      if (status != 0) throw(__LINE__);
      int posX = padding * scaling; // imageDataWriter.drawImage.Geo.dWidth-(scaleBarImage.Geo->dWidth+padding);
      int posY = imageDataWriter.drawImage.geoParams.height - (scaleBarImage.geoParams.height + padding * scaling);
      imageDataWriter.drawImage.draw(posX, posY, 0, 0, &scaleBarImage);
    }

    status = imageDataWriter.end();
    if (status != 0) throw(__LINE__);
    fclose(stdout);
  }
  return status;
}

int CRequest::handleGetCoverageRequest(CDataSource *firstDataSource) {
  int status = 0;

  if (srvParam->requestType != REQUEST_WCS_GETCOVERAGE) {
    return status;
  }

  CBaseDataWriterInterface *wcsWriter = NULL;
  std::string driverName = "ADAGUCNetCDF";
  std::string options;
  std::string mimeType;
  setDimValuesForDataSource(firstDataSource, srvParam);
  if (firstDataSource->getNumTimeSteps() == 0) {
    // Without a file there is nothing to make a coverage from, like for a tiled layer without tiles
    CDBError("No data found for coverage %s", firstDataSource->layerName.c_str());
    return 1;
  }

  for (const auto &WCSFormat: srvParam->cfg->WCS[0].WCSFormat) {
    if (srvParam->Format == WCSFormat.attr.name) {
      driverName = WCSFormat.attr.driver;
      options = WCSFormat.attr.options;
      mimeType = WCSFormat.attr.mimetype;
      break;
    }
  }

  WCSDriver driver = getWCSDriver(driverName, srvParam->Format);
  if (driver == WCSDriver::Unsupported) {
    CDBError("%s", getUnsupportedWCSDriverMessage(driverName, srvParam->Format).c_str());
    return 1;
  }
  if (!options.empty() && !CT::equalsIgnoreCase(driverName, "ADAGUCNetCDF")) {
    CDBWarning("WCSFormat \"%s\": options=\"%s\" are not supported for driver %s and are ignored", srvParam->Format.c_str(), options.c_str(), driverName.c_str());
  }
  if (driver == WCSDriver::NetCDF) {
    CDBDebug("Creating CNetCDFDataWriter");
    wcsWriter = new CNetCDFDataWriter();
  } else {
    wcsWriter = new CGridFileDataWriter(driver, mimeType);
  }
  try {
    try {
      for (auto dataSource: dataSources) {
        status = wcsWriter->init(srvParam, dataSource, firstDataSource->getNumTimeSteps());
        if (status != 0) throw(__LINE__);
      }
    } catch (int e) {
      CDBError("Exception code %d", e);

      throw(__LINE__);
    }

    // A step is one value of every dimension: a time and a level, for example. The coverages of a request can have other numbers
    // of steps, like one with levels and one without: each is written for its own steps.
    int numberOfSteps = 0;
    for (auto dataSource: dataSources) {
      numberOfSteps = std::max(numberOfSteps, dataSource->getNumTimeSteps());
    }
    for (int k = 0; k < numberOfSteps; k++) {
      std::vector<CDataSource *> dataSourcesOfStep;
      for (auto dataSource: dataSources) {
        if (k >= dataSource->getNumTimeSteps()) continue;
        dataSource->setTimeStep(k);
        dataSourcesOfStep.push_back(dataSource);
      }

      try {
        status = wcsWriter->addData(dataSourcesOfStep);
      } catch (int e) {
        CDBError("Exception code %d", e);
        throw(__LINE__);
      }
      if (status != 0) throw(__LINE__);
    }
    try {
      status = wcsWriter->end();
      if (status != 0) throw(__LINE__);
    } catch (int e) {
      CDBError("Exception code %d", e);
      throw(__LINE__);
    }
  } catch (int line) {
    CDBDebug("%d", line);
    delete wcsWriter;
    wcsWriter = NULL;
    throw(__LINE__);
  }

  delete wcsWriter;
  wcsWriter = NULL;
  return status;
}
