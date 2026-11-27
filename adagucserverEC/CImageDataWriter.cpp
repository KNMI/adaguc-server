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


#include "utils/sourceExtentToRead.h"
#include "GenericDataWarper/GDWDrawFunctionSettings.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include <iterator>
#include <limits>
#include <tuple>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <regex.h>
#include "CCreateScaleBar.h"
#include "CLegendRenderers/CCreateLegend.h"

#include "CImageDataWriter.h"
#include "Definitions.h"
#include "CStopWatch.h"
#include "CImgWarpNearestNeighbour.h"
#include "CImgWarpNearestRGBA.h"
#include "CImgRenderers/CImgRenderPoints.h"
#include "CImgRenderStippling.h"
#include "CImgRenderPolylines.h"
#include "CStyleConfiguration.h"
#include "CXMLParser.h"
#include "CDebugger.h"
#include "CMakeJSONTimeSeries.h"
#include "CMakeEProfile.h"
#include "CReporter.h"
#include "CImgWarpHillShaded.h"
#include "CImgWarpGeneric/CImgWarpGeneric.h"
#include "CDataPostProcessors/CDataPostProcessor_UVComponents.h"
#include "CDataPostProcessors/CDataPostProcessor_PointsFromGrid.h"
#include "GenericDataWarper/gdwFindPixelExtent.h"
#include "traceTimings/traceTimings.h"
#include "LayerTypeLiveUpdate/LayerTypeLiveUpdate.h"
#include "utils/getFeatureInfoVirtualForSolarTerminator.h"
#include "CUniqueRequests/trajectorySampling.h"
#include "CDataSource.h"
#include "CDrawImage.h"
#include "CImageWarper.h"
#include "CServerParams.h"
#include "Types/GeoParameters.h"
#include "utils/projectionUtils.h"
#include "CServerError.h"

static const bool CIMAGEDATAWRITER_DEBUG = false;

std::string months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
std::map<std::string, CImageDataWriter::ProjCacheInfo> CImageDataWriter::projCacheMap;
std::map<std::string, CImageDataWriter::ProjCacheInfo>::iterator CImageDataWriter::projCacheIter;

CImageDataWriter::ProjCacheInfo CImageDataWriter::GetProjInfo(std::string key, CDrawImage *drawImage, CDataSource *dataSource, CImageWarper *imageWarper, CServerParams *srvParam, int dX, int dY) {
  ProjCacheInfo projCacheInfo;

  try {

    projCacheIter = projCacheMap.find(key);
    if (projCacheIter == projCacheMap.end()) {
      throw 1;
    }
    projCacheInfo = (*projCacheIter).second;

  } catch (int e) {
    projCacheInfo.isOutsideBBOX = false;

    int status = imageWarper->initreproj(dataSource, drawImage->geoParams, &srvParam->cfg->Projection);
    if (status != 0) {
      CDBError("initreproj failed");
      throw(1);
    }

    double x, y, sx, sy;
    sx = dX;
    sy = dY;

    x = double(sx) / double(drawImage->geoParams.width);
    y = double(sy) / double(drawImage->geoParams.height);
    x *= (drawImage->geoParams.bbox.right - drawImage->geoParams.bbox.left);
    y *= (drawImage->geoParams.bbox.bottom - drawImage->geoParams.bbox.top);
    x += drawImage->geoParams.bbox.left;
    y += drawImage->geoParams.bbox.top;

    projCacheInfo.isOutsideBBOX = false;

    double y1 = dataSource->dfBBOX[1];
    double y2 = dataSource->dfBBOX[3];
    double x1 = dataSource->dfBBOX[0];
    double x2 = dataSource->dfBBOX[2];
    if (y2 < y1) {
      if (y1 > -360 && y2 < 360 && x1 > -720 && x2 < 720) {
        double checkBBOX[4];
        for (int j = 0; j < 4; j++) checkBBOX[j] = dataSource->dfBBOX[j];

        bool hasError = false;
        if (imageWarper->reprojpoint_inv(checkBBOX[0], checkBBOX[1]) != 0) hasError = true;
        if (imageWarper->reprojpoint(checkBBOX[0], checkBBOX[1]) != 0) hasError = true;

        if (imageWarper->reprojpoint_inv(checkBBOX[2], checkBBOX[3]) != 0) hasError = true;
        if (imageWarper->reprojpoint(checkBBOX[2], checkBBOX[3]) != 0) hasError = true;

        if (checkBBOX[2] + 200 < dataSource->dfBBOX[2]) {
          checkBBOX[2] += 360;
        }

        if (hasError == false) {
          for (int j = 0; j < 4; j++) dataSource->dfBBOX[j] = checkBBOX[j];
        }
      }
    }

    projCacheInfo.CoordX = x;
    projCacheInfo.CoordY = y;

    imageWarper->reprojpoint(x, y);
    if (isLonLatProjection(dataSource->nativeProj4)) {
      if (x >= -180 && x < 180) {
        while (x < dataSource->dfBBOX[0]) x += 360;
      } else {
        projCacheInfo.isOutsideBBOX = true;
      }
    }

    projCacheInfo.nativeCoordX = x;
    projCacheInfo.nativeCoordY = y;

    x -= dataSource->dfBBOX[0];
    y -= dataSource->dfBBOX[1];
    x /= (dataSource->dfBBOX[2] - dataSource->dfBBOX[0]);
    y /= (dataSource->dfBBOX[3] - dataSource->dfBBOX[1]);
    x *= double(dataSource->dWidth);
    y *= double(dataSource->dHeight);

    projCacheInfo.dWidth = dataSource->dWidth;
    projCacheInfo.dHeight = dataSource->dHeight;
    projCacheInfo.dX = (dataSource->dfBBOX[2] - dataSource->dfBBOX[0]) / double(dataSource->dWidth);
    projCacheInfo.dY = (dataSource->dfBBOX[3] - dataSource->dfBBOX[1]) / double(dataSource->dHeight);

    if (x < 0 || x >= dataSource->dWidth) {
      projCacheInfo.imx = -1;
      projCacheInfo.isOutsideBBOX = true;
    } else {
      projCacheInfo.imx = int(x);
    }
    if (y < 0 || y >= dataSource->dHeight) {
      projCacheInfo.imy = -1;
      projCacheInfo.isOutsideBBOX = true;
    } else {
      projCacheInfo.imy = dataSource->dHeight - (int)y - 1;
    }
    projCacheInfo.lonX = projCacheInfo.CoordX;
    projCacheInfo.lonY = projCacheInfo.CoordY;
    // Get lat/lon
    imageWarper->reprojToLatLon(projCacheInfo.lonX, projCacheInfo.lonY);
    imageWarper->closereproj();
    projCacheMap[key] = projCacheInfo;
  }
  return projCacheInfo;
}

std::vector<std::string> &split(const std::string &s, char delim, std::vector<std::string> &elems) {
  std::stringstream ss(s);
  std::string item;
  while (std::getline(ss, item, delim)) {
    elems.push_back(item);
  }
  return elems;
}

std::vector<std::string> split(const std::string &s, char delim) {
  std::vector<std::string> elems;
  return split(s, delim, elems);
}

CImageDataWriter::CImageDataWriter() {

  // Mode can be "uninitialized"0 "initialized"(1) and "finished" (2)
  writerStatus = uninitialized;
}

int CImageDataWriter::_setTransparencyAndBGColor(CServerParams *srvParam, CDrawImage *drawImage) {
  if (srvParam->Transparent == true) {
    drawImage->enableTransparency(true);
  } else {
    drawImage->enableTransparency(false);
    // Set BGColor
    if (srvParam->BGColor.length() > 0) {
      if (srvParam->BGColor.length() != 8) {
        CDBError("BGCOLOR does not comply to format 0xRRGGBB");
        return 1;
      }
      if (srvParam->BGColor.c_str()[0] != '0' || srvParam->BGColor.c_str()[1] != 'x') {
        CDBError("BGCOLOR does not comply to format 0xRRGGBB");
        return 1;
      }
      int hexa[8];

      for (size_t j = 0; j < 6; j++) {
        hexa[j] = srvParam->BGColor.at(j + 2);
        hexa[j] -= 48;
        if (hexa[j] > 16) hexa[j] -= 7;
      }
      drawImage->setBGColor(hexa[0] * 16 + hexa[1], hexa[2] * 16 + hexa[3], hexa[4] * 16 + hexa[5]);

    } else {
      drawImage->setBGColor(255, 255, 255);
    }
  }
  return 0;
}

CImageDataWriter::GFIValueKind CImageDataWriter::getGFIValueKind(const DataObject *dataObject, double value) {
  if (dataObject->hasNodataValue && (value == dataObject->dfNodataValue || (std::isnan(value) && std::isnan(dataObject->dfNodataValue)))) {
    return GFIValueKind::Missing;
  }
  return std::isnan(value) ? GFIValueKind::NotANumber : GFIValueKind::Valid;
}

double CImageDataWriter::getFeatureInfoGetPointDataResults(CDataSource *dataSource, GetFeatureInfoResult &getFeatureInfoResult, int dataObjectNrInDataSource, int maxPixelDistance,
                                                            size_t elementIndex, GFIValueKind &valueKind) {
  if (dataSource->getDataObject(dataObjectNrInDataSource)->points.size() == 0 || dataSource->getDataObject(dataObjectNrInDataSource)->cdfVariable->getAttributeNE("ADAGUC_SKIP_POINTS") != NULL) {
    return -1;
  }
  int closestIndex = findClosestPoint(dataSource->getDataObject(dataObjectNrInDataSource)->points, getFeatureInfoResult.lon_coordinate, getFeatureInfoResult.lat_coordinate);
  if (closestIndex == -1) {
    return -1;
  }
  /* Now we have detected the closest point, check if it is in a certain distance in the map in pixel coordinates */
  double pointPX = dataSource->getDataObject(dataObjectNrInDataSource)->points[closestIndex].lon, pointPY = dataSource->getDataObject(dataObjectNrInDataSource)->points[closestIndex].lat;
  double gfiPX = getFeatureInfoResult.lon_coordinate, gfiPY = getFeatureInfoResult.lat_coordinate;
  CImageWarper warper;
  /* We can always use LATLONPROJECTION, because getFeatureInfoResult.lon_coordinate and getFeatureInfoResult.lat_coordinate are always converted to latlon in CImageDataWriter */
  int status = warper.initreproj(LATLONPROJECTION, srvParam->geoParams, &srvParam->cfg->Projection);
  if (status != 0) {
    CDBError("Unable to initialize projection");
  }
  warper.reprojpoint_inv_topx(pointPX, pointPY, srvParam->geoParams);
  warper.reprojpoint_inv_topx(gfiPX, gfiPY, srvParam->geoParams);
  float pixelDistance = hypot(pointPX - gfiPX, pointPY - gfiPY);

  if (pixelDistance > maxPixelDistance) {
    return -1;
  }

  auto dataObject = dataSource->getDataObject(dataObjectNrInDataSource);
  auto &point = dataObject->points[closestIndex];
  // The element of the data object, not elements.back(): feature properties can follow it
  auto &element = getFeatureInfoResult.elements[elementIndex];
  if (valueKind == GFIValueKind::Missing) {
    valueKind = getGFIValueKind(dataObject, point.v);
    if (dataObject->hasStatusFlag) {
      // Add status flag
      std::string flagMeaning = CDataSource::getFlagMeaningHumanReadable(dataObject->statusFlagList, (int)point.v);
      element.value = CT::printf("%s (%d)", flagMeaning.c_str(), (int)point.v);
      element.units = "";
    } else {
      element.value = CT::printf("%f", point.v);
    }
  }

  // Loop over point paramlist
  for (const auto &param: point.paramList) {
    if (param.key == "station") continue;
    getFeatureInfoResult.elements.push_back(GFIElement());
    auto &pointID = getFeatureInfoResult.elements.back();
    pointID.dataSource = dataSource;
    pointID.cdfDims = *dataSource->getCDFDims();
    pointID.long_name = param.description;
    pointID.var_name = param.key;
    pointID.standard_name = param.key;
    pointID.feature_name = param.key;
    pointID.value = param.value;
    pointID.units = "";
  }
  return pixelDistance;
}

int CImageDataWriter::init(CServerParams *srvParam, CDataSource *dataSource, int) {
  int status = 0;
  if (CIMAGEDATAWRITER_DEBUG) {
    CDBDebug("init");
  }
  if (writerStatus != uninitialized) {
    CDBError("Already initialized");
    return 1;
  }
  this->srvParam = srvParam;

  if (_setTransparencyAndBGColor(this->srvParam, &drawImage) != 0) return 1;

  CStyleConfiguration *styleConfiguration = NULL;

  if (dataSource != NULL) {
    styleConfiguration = dataSource->getStyle();
  }

  if (styleConfiguration != NULL) {

    if (styleConfiguration->renderMethod & RM_RGBA) {

      if (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {
        writerStatus = initialized;
        drawImage.createImage(40, 20);
        return 0;
      }
    }
  }

  // WMS Format in layer always overrides all
  if (dataSource != NULL) {
    if (dataSource->cfgLayer->WMSFormat.size() > 0) {
      if (dataSource->cfgLayer->WMSFormat[0].attr.format == ("image/webp")) {
        srvParam->imageFormat = IMAGEFORMAT_IMAGEWEBP;
      }
      if (dataSource->cfgLayer->WMSFormat[0].attr.quality.empty() == false) {
        srvParam->imageQuality = atoi(dataSource->cfgLayer->WMSFormat[0].attr.quality.c_str());
      }
    }
  }
  // Set font location
  if (srvParam->cfg->WMS[0].ContourFont.size() != 0) {
    if (srvParam->cfg->WMS[0].ContourFont[0].attr.location.empty() == false) {
      drawImage.setTTFFontLocation(srvParam->cfg->WMS[0].ContourFont[0].attr.location.c_str());

      if (srvParam->cfg->WMS[0].ContourFont[0].attr.size.empty() == false) {
        std::string fontSize = srvParam->cfg->WMS[0].ContourFont[0].attr.size.c_str();
        drawImage.setTTFFontSize(std::stod(fontSize));
      }

    } else {
      CDBError("In <Font>, attribute \"location\" missing");
      return 1;
    }
  }

  // Set background opacity, if applicable
  if (srvParam->wmsExtensions.opacity < 100) {
    drawImage.setBackGroundAlpha((unsigned char)(float(srvParam->wmsExtensions.opacity) * 2.55));
  }

  writerStatus = initialized;

  if (srvParam->requestType == REQUEST_WMS_GETMAP) {
    status = drawImage.createImage(srvParam->geoParams);

    if (status != 0) return 1;
  }
  if (srvParam->requestType == REQUEST_WMS_GETLEGENDGRAPHIC) {

    int w = LEGEND_WIDTH;
    int h = LEGEND_HEIGHT;
    if (srvParam->geoParams.width != 1) w = srvParam->geoParams.width;
    if (srvParam->geoParams.height != 1) h = srvParam->geoParams.height;

    if (w > h) {
      status = drawImage.createImage(h, w);
    } else {
      status = drawImage.createImage(w, h);
    }

    if (status != 0) return 1;
  }
  if (srvParam->requestType == REQUEST_WMS_GETFEATUREINFO || srvParam->requestType == REQUEST_WMS_GETHISTOGRAM) {
    drawImage.geoParams = srvParam->geoParams;

    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("/init");
    }
    return 0;
  }

  if (dataSource != NULL) {
    if (styleConfiguration != NULL) {
      if (styleConfiguration->legendIndex != -1) {
        // Create palette for internal WNS layer
        if (dataSource->dLayerType != CConfigReaderLayerTypeGraticule) {
          status = styleConfiguration->createPalette(&srvParam->cfg->Legend[styleConfiguration->legendIndex]);
          if (status != 0) {
            CDBError("Unknown palette type for %s", srvParam->cfg->Legend[styleConfiguration->legendIndex].attr.name.c_str());
            return 1;
          }
        }
      }
    }
  }
  if (CIMAGEDATAWRITER_DEBUG) {
    CDBDebug("/init");
  }
  return 0;
}

double CImageDataWriter::convertValue(CDFType type, void *data, size_t ptr) {
  switch (type) {
  case CDF_CHAR:
    return ((char *)data)[ptr];
  case CDF_BYTE:
    return ((char *)data)[ptr];
  case CDF_UBYTE:
    return ((unsigned char *)data)[ptr];
  case CDF_SHORT:
    return ((short *)data)[ptr];
  case CDF_USHORT:
    return ((ushort *)data)[ptr];
  case CDF_INT:
    return ((int *)data)[ptr];
  case CDF_UINT:
    return ((uint *)data)[ptr];
  case CDF_FLOAT:
    return ((float *)data)[ptr];
  case CDF_DOUBLE:
    return ((double *)data)[ptr];
  default:
    CDBError("Unknown type detected in convertValue, type = %d", type);
    break;
  }
  return 0;
}
void CImageDataWriter::setValue(CDFType type, void *data, size_t ptr, double pixel) {
  if (type == CDF_CHAR || type == CDF_BYTE) ((char *)data)[ptr] = (char)pixel;
  if (type == CDF_UBYTE) ((unsigned char *)data)[ptr] = (unsigned char)pixel;
  if (type == CDF_SHORT) ((short *)data)[ptr] = (short)pixel;
  if (type == CDF_USHORT) ((unsigned short *)data)[ptr] = (unsigned short)pixel;
  if (type == CDF_INT) ((int *)data)[ptr] = (int)pixel;
  if (type == CDF_UINT) ((unsigned int *)data)[ptr] = (unsigned int)pixel;
  if (type == CDF_FLOAT) ((float *)data)[ptr] = (float)pixel;
  if (type == CDF_DOUBLE) ((double *)data)[ptr] = (double)pixel;
}

int CImageDataWriter::getFeatureInfo(std::vector<CDataSource *> dataSources, int dataSourceIndex, int dX, int dY) {
  CImageWarper imageWarper;
  StopWatch_Measure("getFeatureInfo");

  if (CIMAGEDATAWRITER_DEBUG) {
    CDBDebug("[getFeatureInfo] %lu, %d, [%d,%d]", dataSources.size(), dataSourceIndex, dX, dY);
  }
  int status = 0;
  isProfileData = false;
  if (srvParam->isTrajectory && validateTrajectorySources(dataSources) != 0) return 1;
  for (auto dataSource: dataSources) {
    if (dataSource == NULL) {
      CDBError("dataSource == NULL");
      return 1;
    }

    CDataReader reader;
    if (reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER) != 0) {
      if (srvParam->isTrajectory) {
        CDBError("Could not read trajectory grid from %s", dataSource->getFileName().c_str());
        return 1;
      }
      // Let regular feature-info requests handle failures per step
      CDBDebug("Could not read initial header from %s", dataSource->getFileName().c_str());
    }
    if (srvParam->isTrajectory) {
      status = CMakeJSONTimeSeries::MakeJSONTimeSeries(&drawImage, &imageWarper, dataSource, dX, dY, &gfiStructure);
      if (status != 0) return status;
      continue;
    }
    auto &getFeatureInfoResult = getFeatureInfoResultList.emplace_back();
    bool sameHeaderForAll = false;
    bool openAll = false;

    bool everythingIsInBBOX = true;

    if (dataSource->getNumDataObjects() > 0) {
      if (dataSource->getFirstAvailableDataObject()->cdfVariable != NULL) {
        if (dataSource->getFirstAvailableDataObject()->cdfVariable->getAttributeNE("ADAGUC_VECTOR") != NULL) {
          openAll = true;
        }

        if (dataSource->getFirstAvailableDataObject()->cdfVariable->getAttributeNE("ADAGUC_POINT") != NULL) {
          openAll = true;
        }

        if (dataSource->getFirstAvailableDataObject()->cdfVariable->getAttributeNE("UGRID_MESH") != NULL) {
          openAll = true;
        }
        if (dataSource->getFirstAvailableDataObject()->cdfVariable->getAttributeNE("ADAGUC_PROFILE") != NULL) {
          isProfileData = true;
        }
        if (dataSource->getFirstAvailableDataObject()->cdfObject->getAttributeNE("ADAGUC_GEOJSON") != NULL) {
          openAll = true;
        }

        if (dataSource->getFirstAvailableDataObject()->cdfObject->getAttributeNE("USE_ADAGUC_LATLONBNDS_CONVERTER") != NULL) {
          openAll = true;
        }

        if (dataSource->getFirstAvailableDataObject()->cdfObject->getAttributeNE(CDATAPOSTPROCESSOR_CDDPUVCOMPONENTS_ID) != NULL) {
          sameHeaderForAll = true;
        }

        if (dataSource->cfgLayer->FilePath.size() == 1 && dataSource->cfgLayer->FilePath[0].attr.gfi_openall == ("true")) {
          openAll = true;
        }
        if (dataSource->cfgLayer->FilePath.size() == 1 && dataSource->cfgLayer->FilePath[0].attr.gfi_openall == ("headers")) {
          sameHeaderForAll = true;
        }
      }
    }

    if (dataSource->cfgLayer->TileSettings.size() == 1) {
      openAll = true;
    }
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("isProfileData:[%d] openAll:[%d] sameHeaderForAll:[%d] infoFormat:[%s]", isProfileData, openAll, sameHeaderForAll, srvParam->InfoFormat.c_str());
    }
    if (isProfileData) {
      int status = CMakeEProfile::MakeEProfile(&drawImage, &imageWarper, dataSource, dX, dY, eProfileJson);
      if (status != 0) {
        CDBError("CMakeEProfile::MakeEProfile failed");
        return status;
      }
    } else if (sameHeaderForAll == false && openAll == false && srvParam->InfoFormat == ("application/json")) {
      int status = CMakeJSONTimeSeries::MakeJSONTimeSeries(&drawImage, &imageWarper, dataSource, dX, dY, &gfiStructure);
      if (status != 0) {
        CDBError("CMakeJSONTimeSeries::MakeJSONTimeSeries failed");
        return status;
      }
    } else {
      CDBDebug("Num time steps for dataSource %d", dataSource->getNumTimeSteps());

      // Files can share dimension values, for example point data split over several files with the same time. Per dimension key
      // (dimension values and data object) one result is kept: a valid value before NaN before a missing value, then the one closest
      // to the clicked location (a value from the grid, or the nearest point). When equal, the later file wins, as it is drawn on top in GetMap.
      struct DimKeyResult {
        GFIValueKind valueKind;
        double distance;                  // In pixels, 0 for a value from the grid, infinity when there is no value and no point
        std::vector<GFIElement> elements; // The element of the data object, followed by the parameters of its point or feature
        bool isPreferredOver(const DimKeyResult &other) const { return std::tie(valueKind, distance) <= std::tie(other.valueKind, other.distance); }
      };
      std::vector<std::string> dimKeyOrder;
      std::map<std::string, DimKeyResult> dimKeyResults;

      for (int step = 0; step < dataSource->getNumTimeSteps(); step++) {
        dataSource->setTimeStep(step);

        CCDFDims *cdfDims = dataSource->getCDFDims();

        // Copy layer name
        getFeatureInfoResult.layerName = dataSource->layerName;
        getFeatureInfoResult.layerTitle = dataSource->layerName;

        getFeatureInfoResult.dataSourceIndex = dataSourceIndex;

        if (CIMAGEDATAWRITER_DEBUG) {
          CDBDebug("Processing dataSource %s with result %d of %d results (%d) %f", dataSource->getLayerName(), step, dataSource->getNumTimeSteps(),
                   dataSource->getFirstAvailableDataObject()->hasNodataValue, dataSource->getFirstAvailableDataObject()->dfNodataValue);
        }

        CDataReader reader;
        {
          if (openAll) {
            if (CIMAGEDATAWRITER_DEBUG) {
              CDBDebug("OPEN ALL");
            }
            status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_ALL);
          } else {
            if (CIMAGEDATAWRITER_DEBUG) {
              CDBDebug("OPEN Header");
            }
            // Open the header for every step: the single cell read below replaces the grid geometry
            // of the data source (dWidth, dHeight, dfBBOX) by that of the cell.
            status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER);
          }

          if (status != 0) {
            CDBError("Could not open file: %s", dataSource->getFileName().c_str());
            return 1;
          }
        }

        std::string ckey = CT::printf("%d:%d:%d:%d:%s:%f:%f:%f:%f", dX, dY, dataSource->dWidth, dataSource->dHeight, dataSource->nativeProj4.c_str(), dataSource->dfBBOX[0], dataSource->dfBBOX[1],
                                      dataSource->dfBBOX[2], dataSource->dfBBOX[3]);
        CImageDataWriter::ProjCacheInfo projCacheInfo = GetProjInfo(ckey, &drawImage, dataSource, &imageWarper, srvParam, dX, dY);

        // Projections coordinates in latlon
        getFeatureInfoResult.lon_coordinate = projCacheInfo.lonX;
        getFeatureInfoResult.lat_coordinate = projCacheInfo.lonY;

        // Pixel X and Y on the image
        getFeatureInfoResult.x_imagePixel = dX;
        getFeatureInfoResult.y_imagePixel = dY;

        // Projection coordinates X and Y on the image
        getFeatureInfoResult.x_imageCoordinate = projCacheInfo.CoordX;
        getFeatureInfoResult.y_imageCoordinate = projCacheInfo.CoordY;

        // Projection coordinates X and Y in the raster
        getFeatureInfoResult.x_rasterCoordinate = projCacheInfo.nativeCoordX;
        getFeatureInfoResult.y_rasterCoordinate = projCacheInfo.nativeCoordY;

        // Pixel X and Y on the raster
        getFeatureInfoResult.x_rasterIndex = projCacheInfo.imx;
        getFeatureInfoResult.y_rasterIndex = projCacheInfo.imy;

        if (projCacheInfo.imx >= 0 && projCacheInfo.imy >= 0 && projCacheInfo.imx < projCacheInfo.dWidth && projCacheInfo.imy < projCacheInfo.dHeight && projCacheInfo.isOutsideBBOX == false) {

          if (!openAll) {
            status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_ALL, projCacheInfo.imx, projCacheInfo.imy);
          }
          if (status != 0) {
            CDBError("Could not open file: %s", dataSource->getFileName().c_str());
            return 1;
          }
        }

        if (everythingIsInBBOX == true) {

          // Retrieve variable names
          for (size_t o = 0; o < dataSource->getNumDataObjects(); o++) {

            if (dataSource->getDataObject(o)->filterFromOutput) {
              continue;
            }

            std::string dimkey = "";
            for (size_t j = 0; j < dataSource->requiredDims.size(); j++) {
              CT::printfconcat(dimkey, "[%s=%s]", cdfDims->at(j).value.c_str(), cdfDims->at(j).name.c_str());
            }
            CT::printfconcat(dimkey, "[dataobject=%lu]", o);

            size_t firstElement = getFeatureInfoResult.elements.size();
            getFeatureInfoResult.elements.push_back(GFIElement());
            GFIElement &element = getFeatureInfoResult.elements.back();

            element.dataSource = dataSource;
            // Get variable name
            element.var_name = dObjgetVariableName(*dataSource->getDataObject(o));
            // Get variable units
            std::string units = dObjgetUnits(*dataSource->getDataObject(o));
            element.units = units;

            // Get variable standard name
            CDF::Attribute *attr_standard_name = dataSource->getDataObject(o)->cdfVariable->getAttributeNE("standard_name");
            if (attr_standard_name != NULL) {
              std::string standardName = attr_standard_name->toString();
              element.standard_name = standardName;
              // Make a more clean standard name.
              element.feature_name = CT::printf("%s_%lu", standardName.c_str(), o);
            }
            if (element.standard_name.empty()) {
              element.standard_name = element.var_name;
              element.feature_name = element.var_name;
              element.feature_name = CT::printf("%s_%lu", element.var_name.c_str(), o);
            }

            // Get variable long name
            CDF::Attribute *attr_long_name = dataSource->getDataObject(o)->cdfVariable->getAttributeNE("long_name");
            if (attr_long_name != NULL) {
              element.long_name = attr_long_name->toString();
            } else {
              element.long_name = element.var_name;
            }

            // Assign CDF::Variable Pointer
            element.variable = dataSource->getDataObject(o)->cdfVariable;
            element.value = "nodata";
            element.cdfDims = *dataSource->getCDFDims();
            GFIValueKind valueKind = GFIValueKind::Missing;

            if (projCacheInfo.imx >= 0 && projCacheInfo.imy >= 0 && projCacheInfo.imx < projCacheInfo.dWidth && projCacheInfo.imy < projCacheInfo.dHeight) {
              size_t ptr = 0;
              if (openAll) {
                ptr = projCacheInfo.imx + projCacheInfo.imy * projCacheInfo.dWidth;
              }
              // Recalculate the pointer if there is no associated file
              // Case where calculations are based solely on postprocessors
              if (dataSource->getFileName().empty()) {
                ptr = projCacheInfo.imx + projCacheInfo.imy * projCacheInfo.dWidth;
              }

              dataSource->setTimeStep(step);
              if (dataSource->hasFieldData) {
                double pixel = convertValue(dataSource->getDataObject(o)->cdfVariable->getType(), dataSource->getDataObject(o)->cdfVariable->data, ptr);

                if ((pixel != dataSource->getDataObject(o)->dfNodataValue && dataSource->getDataObject(o)->hasNodataValue == true && pixel == pixel && everythingIsInBBOX == true) ||
                    dataSource->getDataObject(o)->hasNodataValue == false || dataSource->getDataObject(o)->points.size() > 0) {
                  valueKind = getGFIValueKind(dataSource->getDataObject(o), pixel);
                  if (dataSource->getDataObject(o)->hasStatusFlag) {
                    // Add status flag
                    std::string flagMeaning = CDataSource::getFlagMeaningHumanReadable(dataSource->getDataObject(o)->statusFlagList, pixel);
                    element.value = CT::printf("%s (%d)", flagMeaning.c_str(), (int)pixel);
                    element.units = "";
                  } else {
                    element.value = CT::printf("%f", pixel);
                  }
                }

                if (dataSource->getDataObject(o)->features.empty() == false) {
                  int closestIndex = pixel;
                  if (pixel == dataSource->getDataObject(o)->dfNodataValue) {
                    // Find the clicked pixel. For geojson this is done by rendering the polygon on the grid with its index.
                    // For points we will support finding the closest one in the list.
                    CDBDebug("Do findClosestPoint");
                    closestIndex = findClosestPoint(dataSource->getDataObject(o)->points, getFeatureInfoResult.lon_coordinate, getFeatureInfoResult.lat_coordinate);
                    if (closestIndex == -1) {
                      closestIndex = pixel;
                    } else {
                      // Calculate distance in pixels
                      double pointPX = dataSource->getDataObject(o)->points[closestIndex].lon, pointPY = dataSource->getDataObject(o)->points[closestIndex].lat;
                      double gfiPX = getFeatureInfoResult.lon_coordinate, gfiPY = getFeatureInfoResult.lat_coordinate;
                      CImageWarper warper;
                      /* We can always use LATLONPROJECTION, because getFeatureInfoResult.lon_coordinate and getFeatureInfoResult.lat_coordinate are always converted to latlon in CImageDataWriter */
                      int status = warper.initreproj(LATLONPROJECTION, srvParam->geoParams, &srvParam->cfg->Projection);
                      if (status != 0) {
                        CDBError("Unable to initialize projection");
                      }
                      warper.reprojpoint_inv_topx(pointPX, pointPY, srvParam->geoParams);
                      warper.reprojpoint_inv_topx(gfiPX, gfiPY, srvParam->geoParams);
                      float pixelDistance = hypot(pointPX - gfiPX, pointPY - gfiPY);
                      warper.closereproj();

                      if (pixelDistance > 30) {
                        // Too far away: no feature in this file, other files or layers can still have one
                        element.value = "nodata";
                        valueKind = GFIValueKind::Missing;
                        closestIndex = -1;
                      };
                    }
                  }
                  std::map<int, CFeature>::iterator featureIt = dataSource->getDataObject(o)->features.find(closestIndex);
                  if (featureIt != dataSource->getDataObject(o)->features.end()) {
                    CFeature *feature = &featureIt->second;
                    if (feature->paramMap.empty() == false) {
                      for (auto [propertyName, propertyValue]: feature->paramMap) {
                        getFeatureInfoResult.elements.push_back(GFIElement());
                        GFIElement &featureParam = getFeatureInfoResult.elements.back();
                        featureParam.dataSource = dataSource;
                        featureParam.cdfDims = *dataSource->getCDFDims();
                        featureParam.long_name = propertyName.c_str();
                        featureParam.var_name = propertyName.c_str();
                        featureParam.standard_name = propertyName.c_str();
                        featureParam.feature_name = propertyName.c_str();
                        featureParam.value = propertyValue;
                        featureParam.units = "";
                      }
                    }
                  }
                }

              } else {

                element.value = "nodata";
              }
            }
            double pointDistance = getFeatureInfoGetPointDataResults(dataSource, getFeatureInfoResult, o, 30, firstElement, valueKind);

            // Move the elements of this data object out of the result, they are added back below for the preferred file
            DimKeyResult result = {.valueKind = valueKind,
                                   .distance = pointDistance >= 0                       ? pointDistance
                                               : valueKind == GFIValueKind::Missing ? std::numeric_limits<double>::infinity()
                                                                                     : 0,
                                   .elements = {std::make_move_iterator(getFeatureInfoResult.elements.begin() + firstElement), std::make_move_iterator(getFeatureInfoResult.elements.end())}};
            getFeatureInfoResult.elements.resize(firstElement);
            auto it = dimKeyResults.find(dimkey);
            if (it == dimKeyResults.end()) {
              dimKeyOrder.push_back(dimkey);
              dimKeyResults.emplace(dimkey, std::move(result));
            } else if (result.isPreferredOver(it->second)) {
              it->second = std::move(result);
            }
          }
        }
      }
      for (const auto &dimkey: dimKeyOrder) {
        auto &elements = dimKeyResults[dimkey].elements;
        getFeatureInfoResult.elements.insert(getFeatureInfoResult.elements.end(), std::make_move_iterator(elements.begin()), std::make_move_iterator(elements.end()));
      }
    }
  }

  for (auto &gfiResult: getFeatureInfoResultList) {
    if (gfiResult.elements.size() > 0) {
      gfiResult.layerTitle = gfiResult.elements[0].long_name;
    }
  }

  return 0;
}

void CImageDataWriter::setDate(const std::string &date) {
  drawImage.setTextStroke(drawImage.geoParams.width - 170, 5, 0, date.c_str(), NULL, 12.0, 0.75, CColor(0, 0, 0, 255), CColor(255, 255, 255, 255));
}

CImageDataWriter::IndexRange::IndexRange() {
  min = 0;
  max = 0;
}

CImageDataWriter::IndexRange::IndexRange(int min, int max) {
  this->min = min;
  this->max = max;
}

std::vector<CImageDataWriter::IndexRange> getIndexRangesForRegex(const std::string &match, const std::vector<std::string> &attributeValues) {
  std::vector<CImageDataWriter::IndexRange> ranges;
  int ret;
  regex_t regex;
  ret = regcomp(&regex, match.c_str(), 0);

  if (!ret) {
    int first = -1;
    int last = -1;
    for (size_t i = 0; i < attributeValues.size(); i++) {
      int matched = 1;
      if (attributeValues[i].length() > 0) {
        matched = regexec(&regex, attributeValues[i].c_str(), 0, NULL, 0);
      }

      if (matched == 0) {
        if (first == -1) {
          first = i;
          last = i + 1;
        } else {
          if ((i - last) > 0) {
            ranges.push_back(CImageDataWriter::IndexRange(first, last));
            first = i;
            last = i + 1;
          } else {
            last = i + 1;
          }
        }
      }
    }
    ranges.push_back(CImageDataWriter::IndexRange(first, last));
  }
  regfree(&regex);
  return ranges;
}

int CImageDataWriter::getFeatureInfoVirtual(std::vector<CDataSource *> dataSources, int dataSourceIndex, int dX, int dY, CServerParams *srvParams) {
  return getFeatureInfoVirtualForSolarTerminator(this, dataSources, dataSourceIndex, dX, dY, srvParams);
}

// GetMap can read only the part of the grid that the image shows, see findSourceExtentToRead, when the image is the same as with the
// whole grid: for a layer of a grid in a file, drawn cell by cell, or from a cell and the cells next to it. extraCells becomes the
// number of cells around a cell that the style uses beyond those.
// Not for what is drawn from the whole grid, or what is not known to be the same:
// - Wind barbs, vectors, points, polygons and stippling: which ones are drawn can depend on where the grid starts.
// - Data post processors, except those that change every cell on its own.
static bool drawsTheSameFromAPartOfTheGrid(CDataSource *dataSource, int &extraCells) {
  extraCells = 0;
  if (dataSource->dLayerType != CConfigReaderLayerTypeDataBase || dataSource->cfgLayer == nullptr) return false;
  CStyleConfiguration *styleConfiguration = dataSource->getStyle();
  if (styleConfiguration == nullptr) return false;

  const int cellByCell = RM_NEAREST | RM_BILINEAR | RM_SHADED | RM_CONTOUR | RM_RGBA | RM_HILLSHADED | RM_GENERIC;
  auto renderMethod = styleConfiguration->renderMethod;
  if (renderMethod == RM_UNDEFINED || (renderMethod & ~cellByCell) != 0) return false;
  if (!styleConfiguration->vectorIntervals.empty() || !styleConfiguration->thinningList.empty() || !styleConfiguration->featureIntervals.empty()) return false;

  static const std::vector<std::string> perCell = {"metadata_variable", "convert_units", "toknots", "windspeed_knots_to_ms", "ax+b", "dbztorr"};
  auto isPerCell = [](const std::string &algorithm) { return std::find(perCell.begin(), perCell.end(), algorithm) != perCell.end(); };
  for (const auto &processor : dataSource->cfgLayer->DataPostProc) {
    if (!isPerCell(processor.attr.algorithm)) return false;
  }
  for (const auto &processor : styleConfiguration->dataPostProcessors) {
    if (!isPerCell(processor.attr.algorithm)) return false;
  }

  // Hill shading uses the cells up to three further
  if (renderMethod & RM_HILLSHADED) extraCells = 2;
  // A smoothing filter takes the mean of the cells within its radius
  if (!styleConfiguration->smoothingFilterVector.empty() && !styleConfiguration->smoothingFilterVector.back().elementValue.empty()) {
    double radius = atof(styleConfiguration->smoothingFilterVector.back().elementValue.c_str());
    if (!(radius >= 0) || radius > 1000) return false;
    extraCells += int(std::ceil(radius)) + 1;
  }
  return true;
}

// The colours of the image come from the shade intervals of the style, each with its own minimum, maximum and colour, and not from
// the legend. Then a legend that stretches to the lowest and highest value of the data does not change the image.
// Call after the header of the data source is opened.
static bool coloursComeFromShadeIntervals(CDataSource *dataSource, CDrawImage *drawImage, CServerParams *srvParam) {
  // A legend that is drawn in the image shows the lowest and highest value
  if (!srvParam->showLegendInImage.empty() && srvParam->showLegendInImage != "false") return false;
  CStyleConfiguration *styleConfiguration = dataSource->getStyle();
  if (styleConfiguration == nullptr || dataSource->getFirstAvailableDataObject() == nullptr) return false;
  // Only for the generic renderer: it is known to take its colours from the intervals
  const int genericRenderer = RM_BILINEAR | RM_SHADED | RM_CONTOUR | RM_GENERIC;
  if ((styleConfiguration->renderMethod & genericRenderer) == 0 || (styleConfiguration->renderMethod & ~genericRenderer) != 0) return false;
  GDWDrawFunctionSettings settings = getDrawFunctionSettings(dataSource, drawImage, styleConfiguration);
  return settings.isUsingShadeIntervals && settings.shadeInterval <= 0 && !settings.intervals.empty() && !settings.drawgridboxoutline;
}

int CImageDataWriter::warpImage(CDataSource *dataSource, CDrawImage *drawImage) {

  // Open the data of this dataSource
  int status = 0;

  CDataReader reader;

  // Read only the part of the grid that the image shows, when the layer is drawn the same from that part
  AxesOfExtent axesOfExtent;
  bool readsSourceExtent = false;
  int extraCells = 0;
  if (drawsTheSameFromAPartOfTheGrid(dataSource, extraCells)) {
    status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER);
    if (status != 0) {
      CDBError("Could not open file: %s", dataSource->getFileName().c_str());
      return 1;
    }
    // A legend without a scale stretches to the lowest and highest value of the data, which are those of the whole grid: the colours
    // of a part would be other ones. Unless the colours do not come from the legend.
    bool coloursNeedTheWholeGrid = dataSource->stretchMinMax && dataSource->hasFieldData && !coloursComeFromShadeIntervals(dataSource, drawImage, srvParam);
    if (!coloursNeedTheWholeGrid && dataSource->hasFieldData) {
      CImageWarper extentWarper;
      if (extentWarper.initreproj(dataSource, drawImage->geoParams, &srvParam->cfg->Projection) == 0) {
        std::string destinationProj4 = CImageWarper::getProj4FromId(dataSource, drawImage->geoParams.crs);
        bool worldRepeats = !getWorldShifts(destinationProj4, drawImage->geoParams.bbox, extentWarper).empty();
        int sourceExtent[4];
        bool partOfTheGrid = findSourceExtentToRead(dataSource, drawImage->geoParams, &extentWarper, worldRepeats, extraCells, sourceExtent);
        // At the edges of the grid, hill shading takes the cells of the other side of the grid: those of the whole grid
        if (partOfTheGrid && (dataSource->getStyle()->renderMethod & RM_HILLSHADED)) {
          partOfTheGrid = sourceExtent[0] > 0 && sourceExtent[1] > 0 && sourceExtent[2] < dataSource->dWidth && sourceExtent[3] < dataSource->dHeight;
        }
        if (partOfTheGrid) {
          readsSourceExtent = true;
          axesOfExtent.dataSource = dataSource;
          CDBDebug("Reading columns %d to %d and rows %d to %d of the grid of %d x %d cells", sourceExtent[0], sourceExtent[2], sourceExtent[1], sourceExtent[3], dataSource->dWidth, dataSource->dHeight);
          status = reader.openExtent(dataSource, CNETCDFREADER_MODE_OPEN_EXTENT, sourceExtent);
        }
      }
    }
  }
  if (!readsSourceExtent) {
    status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_ALL);
  }

  if (status != 0) {
    CDBError("Could not open file: %s", dataSource->getFileName().c_str());
    return 1;
  }

  CImageWarperRenderInterface *imageWarperRenderer;
  CStyleConfiguration *styleConfiguration = dataSource->getStyle();
  if (styleConfiguration == nullptr) {
    CDBError("Unable to get style for layer %s", dataSource->layerName.c_str());
    reader.close();
    return 1;
  }
  auto renderMethod = styleConfiguration->renderMethod;

  /** Apply FeatureInterval config */

  if (styleConfiguration->featureIntervals.size() > 0) {
    int numFeatures = 0;
    try {
      auto firstDo = dataSource->getFirstAvailableDataObject();
      if (firstDo != nullptr && firstDo->cdfObject != nullptr) {
        numFeatures = firstDo->cdfObject->getDimensionThrows("features")->getSize();
      }
    } catch (int e) {
      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Note: While configuring featureInterval: Unable to find features variable");
      }
    }
    if (numFeatures > 0) {
      std::vector<std::string> attributeValues(numFeatures);
      /* Loop through all configured FeatureInterval elements */
      for (size_t j = 0; j < styleConfiguration->featureIntervals.size(); j++) {
        CServerConfig::XMLE_FeatureInterval *featureInterval = &styleConfiguration->featureIntervals[j];
        if (featureInterval->attr.match.empty() == false && featureInterval->attr.matchid.empty() == false) {
          /* Get the matchid attribute for the feature */
          std::string attributeName = featureInterval->attr.matchid;
          for (int featureNr = 0; featureNr < numFeatures; featureNr++) {
            attributeValues[featureNr] = "";
            std::map<int, CFeature>::iterator feature = dataSource->getFirstAvailableDataObject()->features.find(featureNr);
            if (feature != dataSource->getFirstAvailableDataObject()->features.end()) {
              std::map<std::string, std::string>::iterator attributeValueItr = feature->second.paramMap.find(attributeName);
              if (attributeValueItr != feature->second.paramMap.end()) {
                attributeValues[featureNr] = attributeValueItr->second.c_str();
              }
            }
          }
          if (featureInterval->attr.fillcolor.empty() == false) {
            /*
              Make a shade interval configuration based on the match and matchid properties in the GeoJSON.
              The datafield is already populated with the feature indices of the geojson polygon.
              The shadeinterval configuration can style these indices of the polygons with colors.
              Actual rendering of this is done in CImageNearestNeighbour with the _plot function
            */
            std::vector<CImageDataWriter::IndexRange> ranges = getIndexRangesForRegex(featureInterval->attr.match, attributeValues);
            for (size_t i = 0; i < ranges.size(); i++) {
              auto shadeInterval = CServerConfig::XMLE_ShadeInterval();
              shadeInterval.attr.min = ranges[i].min;
              shadeInterval.attr.max = ranges[i].max;
              shadeInterval.attr.fillcolor = featureInterval->attr.fillcolor;
              shadeInterval.attr.bgcolor = featureInterval->attr.bgcolor;
              shadeInterval.attr.label = featureInterval->attr.label;
              styleConfiguration->shadeIntervals.push_back(std::move(shadeInterval));
            }
          }
        }
      }
    }
  }

  CImageWarper imageWarper;
  status = imageWarper.initreproj(dataSource, drawImage->geoParams, &srvParam->cfg->Projection);
  if (status != 0) {
    CDBError("initreproj failed");
    reader.close();
    return 1;
  }

  traceTimingsSpanStart(TraceTimingType::WARPIMAGERENDER);
  /**
   * Use fast nearest neighbourrenderer
   */
  if (renderMethod & RM_NEAREST || renderMethod & RM_POINT_LINEARINTERPOLATION) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgWarpNearestNeighbour");
    }
    if (dataSource->hasFieldData) {
      imageWarperRenderer = new CImgWarpNearestNeighbour();
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }

  /**
   * Use RGBA renderer
   */
  if (renderMethod & RM_RGBA) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgWarpNearestRGBA");
    }
    if (dataSource->hasFieldData) {
      imageWarperRenderer = new CImgWarpNearestRGBA();
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }

  // Generic renderer; also serves legacy bilinear/shaded/contour/vector/barb keywords via getDrawFunctionSettings()/drawContour().
  if (renderMethod & (RM_CONTOUR | RM_BILINEAR | RM_SHADED | RM_VECTOR | RM_BARB | RM_GENERIC)) {
    // Backfill a default <Vector>/<Thinning>/pointsfromgrid for old barb/vector styles that relied on CImgWarpBilinear's built-in defaults.
    // RM_THIN alone is excluded: CImgWarpBilinear's "thin" was a dead no-op, so keep that style a no-op too.
    if ((renderMethod & RM_VECTOR || renderMethod & RM_BARB) && dataSource->hasFieldData) {
      if (styleConfiguration->vectorIntervals.empty()) {
        CServerConfig::XMLE_Vector defaultVector;
        defaultVector.attr.vectorstyle = (renderMethod & RM_BARB) ? "barb" : "vector";
        defaultVector.attr.linecolor = "#0000FF";
        defaultVector.attr.outlinewidth = 0;
        for (const auto &renderSetting: styleConfiguration->renderSettings) {
          if (renderSetting.attr.rendertextforvectors == "true") {
            defaultVector.attr.plotvalue = "true";
          }
        }
        styleConfiguration->vectorIntervals.push_back(defaultVector);
      }
      if (styleConfiguration->thinningList.empty()) {
        CServerConfig::XMLE_Thinning defaultThinning;
        defaultThinning.attr.radius = "40";
        styleConfiguration->thinningList.push_back(defaultThinning);
      }
      if (dataSource->getFirstAvailableDataObject()->points.size() == 0) {
        // CImgWarpBilinear always required speed_component/direction_component from pointsfromgrid.
        CServerConfig::XMLE_DataPostProc pointsFromGridProc;
        pointsFromGridProc.attr.algorithm = CDATAPOSTPROCESSOR_PointsFromGrid_ID;
        pointsFromGridProc.attr.select = "speed_component,direction_component";
        CDPPointsFromGrid().execute(&pointsFromGridProc, dataSource, CDATAPOSTPROCESSOR_RUNAFTERREADING);
      }
    }

    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgWarpGeneric");
    }
    if (dataSource->hasFieldData) {
      imageWarperRenderer = new CImgWarpGeneric();
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }

  /**
   * Use HillShade renderer
   */
  if (renderMethod & RM_HILLSHADED) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgWarpHillShaded");
    }
    if (dataSource->hasFieldData) {
      imageWarperRenderer = new CImgWarpHillShaded();
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }

  /**
   * Use stippling renderer
   */
  if (renderMethod & RM_STIPPLING) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgRenderStippling");
    }
    if (dataSource->hasFieldData) {
      imageWarperRenderer = new CImgRenderStippling();
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }

  /**
   * Use point renderer
   */
  if (dataSource->getFirstAvailableDataObject()->points.size() != 0) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Using CImgRenderPoints");
    }
    CImgRenderPoints imageWarperRenderer;
    imageWarperRenderer.render(&imageWarper, dataSource, drawImage);
  }

  /**
   * Use polyline renderer
   */
  if (renderMethod & RM_POLYLINE || renderMethod & RM_POLYGON) {
    if (dataSource->featureSet.length() != 0) {
      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Using CImgRenderPolylines");
      }
      imageWarperRenderer = new CImgRenderPolylines();
      std::string renderMethodAsString = getRenderMethodAsString(renderMethod);
      imageWarperRenderer->set(renderMethodAsString.c_str());
      imageWarperRenderer->render(&imageWarper, dataSource, drawImage);
      delete imageWarperRenderer;
    }
  }
  StopWatch_Measure("Thread[%d]: warp finished", dataSource->threadNr);

  traceTimingsSpanEnd(TraceTimingType::WARPIMAGERENDER);
  reader.close();

  return 0;
}

int CImageDataWriter::addData(std::vector<CDataSource *> &dataSources) {
  if (CIMAGEDATAWRITER_DEBUG) {
    CDBDebug("addData");
  }
  int status = 0;

  if (CIMAGEDATAWRITER_DEBUG) {
    CDBDebug("Draw data. dataSources.size() =  %lu", dataSources.size());
  }

  for (size_t j = 0; j < dataSources.size(); j++) {
    CDataSource *dataSource = dataSources[j];

    /* DataBase layers */
    if (dataSource->dLayerType != CConfigReaderLayerTypeGraticule) {
      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Drawingnormal legend");
      }
      if (j != 0) {
        if (CIMAGEDATAWRITER_DEBUG) {
          CDBDebug("REINITLEGEND");
        }

        CStyleConfiguration *styleConfiguration = dataSource->getStyle();
        if (styleConfiguration->legendIndex != -1) {
          status = styleConfiguration->createPalette(&srvParam->cfg->Legend[styleConfiguration->legendIndex]);
          if (status != 0) {
            CDBError("Unknown palette type for %s", srvParam->cfg->Legend[styleConfiguration->legendIndex].attr.name.c_str());
            return 1;
          }
        }
      }

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Start warping");
      }

      traceTimingsSpanStart(TraceTimingType::WARPIMAGE);
      status = warpImage(dataSource, &drawImage);
      traceTimingsSpanEnd(TraceTimingType::WARPIMAGE);

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Finished warping %s for step %d/%d", dataSource->layerName.c_str(), dataSource->getCurrentTimeStep(), dataSource->getNumTimeSteps());
      }
      if (status != 0) {
        CDBError("warpImage for layer %s failed", dataSource->layerName.c_str());
        return status;
      }
    }
    {
      if (status == 0) {

        if (dataSource->cfgLayer->ImageText.size() > 0) {

          std::string imageText = "";
          if (dataSource->cfgLayer->ImageText[0].elementValue.empty() == false) {
            imageText = dataSource->cfgLayer->ImageText[0].elementValue;
          }

          if (dataSource->getNumDataObjects() > 0) {
            // Determine ImageText based on configured netcdf attribute
            const char *attrToSearch = dataSource->cfgLayer->ImageText[0].attr.attribute.c_str();
            if (attrToSearch != NULL) {
              try {
                CDF::Attribute *attr = dataSource->getFirstAvailableDataObject()->cdfObject->getAttributeThrows(attrToSearch);
                if (attr->length > 0) {
                  imageText = attrToSearch;
                  imageText += ": ";
                  imageText += attr->toString().c_str();
                }
              } catch (int e) {
              }
            }
          }

          if (imageText.length() > 0) {
            size_t len = imageText.length();
            double scaling = dataSource->getScaling();
            float fontSize = 10;
            if (srvParam->cfg->WMS[0].SubTitleFont.size() > 0) {
              fontSize = atof(srvParam->cfg->WMS[0].SubTitleFont[0].attr.size.c_str());
              fontSize = fontSize * scaling;
            }
            drawImage.drawText(int(drawImage.geoParams.width / 2 - len * 3), drawImage.geoParams.height - 2 * fontSize, srvParam->cfg->WMS[0].SubTitleFont[0].attr.location.c_str(), fontSize, 0,
                               imageText.c_str(), CColor(0, 0, 0, 255));
          }
        }
      }
    }

    // draw a grid in lat/lon coordinates.
    if (dataSource->cfgLayer->Grid.size() == 1) {
      double gridSize = 10;
      double precision = 0.25;
      double numTestSteps = 5;
      CColor textColor = standardCColorTranslucentBlack;
      float lineWidth = 0.25;
      CColor lineColor = standardCColorDarkGray;

      if (dataSource->cfgLayer->Grid[0].attr.resolution.empty() == false) {
        gridSize = atof(dataSource->cfgLayer->Grid[0].attr.resolution.c_str());
      }
      precision = gridSize / 10;
      if (dataSource->cfgLayer->Grid[0].attr.precision.empty() == false) {
        precision = atof(dataSource->cfgLayer->Grid[0].attr.precision.c_str());
      }

      bool useProjection = true;

      if (srvParam->geoParams.crs == ("EPSG:4326")) {
        useProjection = false;
      }
      CImageWarper imageWarper;
      if (useProjection) {
        if (CIMAGEDATAWRITER_DEBUG) {
          CDBDebug("initreproj latlon");
        }
        int status = imageWarper.initreproj(LATLONPROJECTION, drawImage.geoParams, &srvParam->cfg->Projection);
        if (status != 0) {
          CDBError("initreproj failed");
          return 1;
        }
      }

      f8point topLeft;
      f8box latLonBBOX;
      // Find lat lon BBox;
      topLeft.x = srvParam->geoParams.bbox.left;

      topLeft.y = srvParam->geoParams.bbox.bottom;
      if (useProjection) {
        imageWarper.reprojpoint(topLeft);
      }

      latLonBBOX.left = topLeft.x;
      latLonBBOX.right = topLeft.x;
      latLonBBOX.top = topLeft.y;
      latLonBBOX.bottom = topLeft.y;

      double numStepsX = (srvParam->geoParams.bbox.right - srvParam->geoParams.bbox.left) / numTestSteps;
      double numStepsY = (srvParam->geoParams.bbox.top - srvParam->geoParams.bbox.bottom) / numTestSteps;
      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("dfBBOX: %f, %f, %f, %f", srvParam->geoParams.bbox.left, srvParam->geoParams.bbox.bottom, srvParam->geoParams.bbox.right, srvParam->geoParams.bbox.top);
      }
      for (double y = srvParam->geoParams.bbox.bottom; y < srvParam->geoParams.bbox.top + numStepsY; y = y + numStepsY) {
        for (double x = srvParam->geoParams.bbox.left; x < srvParam->geoParams.bbox.right + numStepsX; x = x + numStepsX) {
          if (CIMAGEDATAWRITER_DEBUG) {
            CDBDebug("xy: %f, %f", x, y);
          }
          topLeft.x = x;
          topLeft.y = y;
          if (useProjection) {
            imageWarper.reprojpoint(topLeft);
          }
          if (topLeft.x < latLonBBOX.left) latLonBBOX.left = topLeft.x;
          if (topLeft.x > latLonBBOX.right) latLonBBOX.right = topLeft.x;
          if (topLeft.y < latLonBBOX.top) latLonBBOX.top = topLeft.y;
          if (topLeft.y > latLonBBOX.bottom) latLonBBOX.bottom = topLeft.y;
        }
      }

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("SIZE: %f, %f, %f, %f", latLonBBOX.left, latLonBBOX.right, latLonBBOX.top, latLonBBOX.bottom);
      }

      latLonBBOX.left = double(int(latLonBBOX.left / gridSize)) * gridSize - gridSize;
      latLonBBOX.right = double(int(latLonBBOX.right / gridSize)) * gridSize + gridSize;
      latLonBBOX.top = double(int(latLonBBOX.top / gridSize)) * gridSize - gridSize;
      latLonBBOX.bottom = double(int(latLonBBOX.bottom / gridSize)) * gridSize + gridSize;

      int numPointsX = int((latLonBBOX.right - latLonBBOX.left) / precision);
      int numPointsY = int((latLonBBOX.bottom - latLonBBOX.top) / precision);
      numPointsX++;
      numPointsY++;

      size_t numPoints = numPointsX * numPointsY;

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("numPointsX = %d, numPointsY = %d", numPointsX, numPointsY);
      }

      f8point *gridP = new f8point[numPoints];

      for (int y = 0; y < numPointsY; y++) {
        for (int x = 0; x < numPointsX; x++) {
          double gx = latLonBBOX.left + precision * double(x);
          double gy = latLonBBOX.top + precision * double(y);
          size_t p = x + y * numPointsX;
          gridP[p].x = gx;
          gridP[p].y = gy;
          if (useProjection) {
            imageWarper.reprojpoint_inv(gridP[p]);
          }
          CoordinatesXYtoScreenXY(gridP[p], srvParam->geoParams);
        }
      }

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Drawing horizontal lines");
      }

      bool drawText = false;
      const char *fontLoc = NULL;
      float fontSize = 6.0;
      if (srvParam->cfg->WMS[0].GridFont.size() == 1) {

        fontLoc = srvParam->cfg->WMS[0].GridFont[0].attr.location.c_str();
        fontSize = atof(srvParam->cfg->WMS[0].GridFont[0].attr.size.c_str());
        drawText = true;
      }

      int s = int(gridSize / precision);
      if (s <= 0) s = 1;
      std::string message;
      for (int y = 0; y < numPointsY; y = y + s) {
        bool drawnTextLeft = false;
        bool drawnTextRight = false;
        for (int x = 0; x < numPointsX - 1; x++) {
          size_t p = x + y * numPointsX;
          if (p < numPoints) {
            drawImage.line(gridP[p].x, gridP[p].y, gridP[p + 1].x, gridP[p + 1].y, lineWidth, lineColor);
            if (drawnTextRight == false) {
              if (gridP[p].x > srvParam->geoParams.width && gridP[p].y > 0) {
                drawnTextRight = true;
                double gy = latLonBBOX.top + precision * double(y);
                message = CT::printf("%2.1f", gy);
                int ty = int(gridP[p].y);
                int tx = int(gridP[p].x);
                if (ty < 8) {
                  ty = 8;
                }
                if (tx > srvParam->geoParams.width - 30) tx = srvParam->geoParams.width - 1;
                tx -= 17;

                if (drawText) drawImage.drawText(tx, ty - 2, fontLoc, fontSize, 0, message.c_str(), textColor);
              }
            }
            if (drawnTextLeft == false) {
              if (gridP[p].x > 0 && gridP[p].y > 0) {
                drawnTextLeft = true;
                double gy = latLonBBOX.top + precision * double(y);
                message = CT::printf("%2.1f", gy);
                int ty = int(gridP[p].y);
                int tx = int(gridP[p].x);
                if (ty < 8) {
                  ty = 0;
                }
                if (tx < 15) tx = 0;
                tx += 2;
                if (drawText) drawImage.drawText(tx, ty - 2, fontLoc, fontSize, 0, message.c_str(), textColor);
              }
            }
          }
        }
      }

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Drawing vertical lines");
      }
      for (int x = 0; x < numPointsX; x = x + s) {
        bool drawnTextTop = false;
        bool drawnTextBottom = false;
        for (int y = numPointsY - 2; y >= 0; y--) {
          size_t p = x + y * numPointsX;
          if (p < numPoints) {
            drawImage.line(gridP[p].x, gridP[p].y, gridP[p + numPointsX].x, gridP[p + numPointsX].y, lineWidth, lineColor);

            if (drawnTextBottom == false) {
              if (gridP[p].x > 0 && gridP[p].y > srvParam->geoParams.height) {
                drawnTextBottom = true;
                double gx = latLonBBOX.left + precision * double(x);
                message = CT::printf("%2.1f", gx);
                int ty = int(gridP[p].y);
                if (ty < 15) ty = 0;
                if (ty > srvParam->geoParams.height) {
                  ty = srvParam->geoParams.height;
                }
                ty -= 2;
                int tx = int((gridP[p]).x + 2);
                if (drawText) drawImage.drawText(tx, ty, fontLoc, fontSize, 0, message.c_str(), textColor);
              }
            }

            if (drawnTextTop == false) {
              if (gridP[p].x > 0 && gridP[p].y > 0) {
                drawnTextTop = true;
                double gx = latLonBBOX.left + precision * double(x);
                message = CT::printf("%2.1f", gx);
                int ty = int(gridP[p].y);
                if (ty < 15) ty = 0;
                ty += 7;
                int tx = int(gridP[p].x) + 2; // if(tx<8){tx=8;ty+=4;}if(ty<15)tx=1;
                if (drawText) drawImage.drawText(tx, ty, fontLoc, fontSize, 0, message.c_str(), textColor);
              }
            }
          }
        }
      }

      if (CIMAGEDATAWRITER_DEBUG) {
        CDBDebug("Delete gridp");
      }

      delete[] gridP;
    }
  }
  return status;
}

CColor getColorForPlot(int plotNr, int nrOfPlots) {

  CColor color = CColor(255, 255, 255, 255);
  if (nrOfPlots < 6) {
    if (plotNr == 0) {
      color = CColor(0, 0, 255, 255);
    }
    if (plotNr == 1) {
      color = CColor(0, 255, 0, 255);
    }
    if (plotNr == 2) {
      color = CColor(255, 0, 0, 255);
    }
    if (plotNr == 3) {
      color = CColor(255, 128, 0, 255);
    }
    if (plotNr == 4) {
      color = CColor(0, 255, 128, 255);
    }
    if (plotNr == 5) {
      color = CColor(255, 0, 128, 255);
    }
    if (plotNr == 6) {
      color = CColor(0, 0, 128, 255);
    }
    if (plotNr == 7) {
      color = CColor(128, 0, 0, 255);
    }
    if (plotNr == 8) {
      color = CColor(0, 128, 0, 255);
    }
    if (plotNr == 9) {
      color = CColor(0, 128, 0, 255);
    }
    if (plotNr == 10) {
      color = CColor(0, 128, 128, 255);
    }
    if (plotNr == 11) {
      color = CColor(128, 128, 0, 255);
    }
  } else {
    color = CColor(0, 255, 0, 255);
  }
  return color;
}

int CImageDataWriter::end() {

  if (writerStatus == uninitialized) {
    CDBError("Not initialized");
    return 1;
  }
  if (writerStatus == finished) {
    CDBError("Already finished");
    return 1;
  }
  writerStatus = finished;
  if (srvParam->requestType == REQUEST_WMS_GETFEATUREINFO) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("end, number of GF results: %lu", getFeatureInfoResultList.size());
    }
    enum ResultFormats { textplain, texthtml, textxml, applicationvndogcgml, imagepng, json, imagepng_eprofile };
    ResultFormats resultFormat = texthtml;

    if (srvParam->InfoFormat == ("text/plain")) resultFormat = textplain;
    if (srvParam->InfoFormat == ("text/xml")) resultFormat = textxml;
    if (srvParam->InfoFormat == ("image/png")) resultFormat = imagepng;

    if (srvParam->InfoFormat == ("application/vnd.ogc.gml")) resultFormat = applicationvndogcgml;

    if (isProfileData) {
      resultFormat = imagepng_eprofile;

      if (srvParam->InfoFormat == ("image/png")) {
        printf("%s%s%c%c\n", "Content-Type:image/png", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
        drawImage.printImagePng8(true);
      } else {
        printf("%s%s%c%c\n", "Content-Type:application/json", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
        printf("%s", eProfileJson.c_str());
      }

      return 0;
    }

    if (CT::indexOf(srvParam->InfoFormat, "application/json") != -1) {

      try {
        if (gfiStructure.get("root") != nullptr || srvParam->isTrajectory) {
          std::string data = gfiStructure.get("root") == nullptr ? "[]" : xmlListToJSON(gfiStructure.getList("root"), CXMLPARSER_JSONMODE_STANDARD);
          if (srvParam->JSONP.length() == 0) {
            printf("%s%s%c%c\n", "Content-Type: application/json", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
          } else {
            printf("%s%s%c%c", "Content-Type: application/javascript", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
            printf("\n%s(", srvParam->JSONP.c_str());
          }
          puts(data.c_str());
          if (srvParam->JSONP.length() != 0) {
            printf(");");
          }
          resetErrors();
          writerStatus = finished;
          return 0;
        }
      } catch (int e) {
      }
      resultFormat = json;
    }

    /* Text plain and text html */
    if (resultFormat == textplain || resultFormat == texthtml) {
      std::string resultHTML;
      if (resultFormat == textplain) {
        resultHTML = CT::printf("%s%s%c%c\n", "Content-Type: text/plain", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
      } else {
        resultHTML = CT::printf("%s%s%c%c\n", "Content-Type: text/html", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
      }

      if (resultFormat == texthtml) CT::printfconcat(resultHTML, "<html>\n");

      if (getFeatureInfoResultList.size() == 0) {
        CT::printfconcat(resultHTML, "Query returned no results");
      } else {
        GetFeatureInfoResult *g = &(getFeatureInfoResultList.at(0));
        if (resultFormat == texthtml) {
          CT::printfconcat(resultHTML, "Pointer Coordinates: (lon=%0.2f; lat=%0.2f)<br>\n", g->lon_coordinate, g->lat_coordinate);

        } else {
          CT::printfconcat(resultHTML, "Coordinates - (lon=%0.2f; lat=%0.2f)\n", g->lon_coordinate, g->lat_coordinate);
        }

        for (size_t j = 0; j < getFeatureInfoResultList.size(); j++) {

          GetFeatureInfoResult *g = &(getFeatureInfoResultList.at(j));

          if (resultFormat == texthtml) {
            CT::printfconcat(resultHTML, "<hr/><b>%s (%s)</b><br/>\n", g->layerTitle.c_str(), g->layerName.c_str());
          } else {
            CT::printfconcat(resultHTML, "%s (%s)\n", g->layerTitle.c_str(), g->layerName.c_str());
          }

          std::string currentTimeString = "";

          if (resultFormat == texthtml) {
            CT::printfconcat(resultHTML, "<table>");
          }
          for (size_t elNR = 0; elNR < g->elements.size(); elNR++) {
            GFIElement *e = &(g->elements[elNR]);

            if (resultFormat == texthtml) {
              CT::printfconcat(resultHTML, "<tr>");
            }
            if (resultFormat == texthtml) {
              CT::printfconcat(resultHTML, "<td>&nbsp;</td>");
            } else {
              CT::printfconcat(resultHTML, "  ");
            }
            if (g->elements.size() > 1) {
              if (resultFormat == texthtml) {
                CT::printfconcat(resultHTML, "<td>-</td>");
              } else {
                CT::printfconcat(resultHTML, "- ");
              }
            }
            if (e->value.length() > 0) {
              if (resultFormat == texthtml) {
                if (e->long_name == "pngdata") {
                  std::string newValue = "";
                  size_t color = std::stoi(e->value);
                  newValue = CT::printf("RGB: (%lu, %lu, %lu) / #%s / %s", color % 256, (color >> 8) % 256, (color >> 16) % 256, CT::getHex24(std::stoi(e->value)).c_str(), e->value.c_str());

                  CT::printfconcat(resultHTML, "<td>%s</td><td><b >%s</b><div style=\"background-color:#%s;width:100%%;height:30px;\"/></td>", e->long_name.c_str(), newValue.c_str(),
                                   CT::getHex24(std::stoi(e->value)).c_str());
                } else {

                  CT::printfconcat(resultHTML, "<td>%s</td><td><b>", e->long_name.c_str());
                  if (CT::isNumeric(e->value)) {
                    double value = std::stod(e->value);
                    if (fabs(value) > 0.1) {
                      CT::printfconcat(resultHTML, "%0.2f", value);
                    } else {
                      CT::printfconcat(resultHTML, "%g", value);
                    }
                  } else {
                    CT::printfconcat(resultHTML, "%s", e->value.c_str());
                  }
                  CT::printfconcat(resultHTML, "</b></td>");
                }

              } else {
                CT::printfconcat(resultHTML, "  %s %s", e->long_name.c_str(), e->value.c_str());
              }
              if (e->units.length() > 0) {
                if (e->value != "nodata" && e->value != "") {
                  if (resultFormat == texthtml) {
                    CT::printfconcat(resultHTML, "<td> %s</td>", e->units.c_str());
                  } else {
                    CT::printfconcat(resultHTML, " %s", e->units.c_str());
                  }
                }
              }
            }
            if (resultFormat == texthtml)
              CT::printfconcat(resultHTML, "</tr>\n");
            else
              CT::printfconcat(resultHTML, "\n");
          }
          if (resultFormat == texthtml) {
            CT::printfconcat(resultHTML, "</table>");
          }
        }
      }

      if (resultFormat == texthtml)
        CT::printfconcat(resultHTML, "</html>\n");
      else
        CT::printfconcat(resultHTML, "\n");
      resetErrors();

      printf("%s", resultHTML.c_str());
    } /*End of text html */

    /* Text XML */
    if (resultFormat == applicationvndogcgml) {
      CDBDebug("CREATING GML");
      std::string resultXML = CT::printf("%s%s%c%c\n", "Content-Type: text/xml", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
      CT::printfconcat(resultXML, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n");
      CT::printfconcat(resultXML, "  <FeatureCollection\n");
      CT::printfconcat(resultXML, "          xmlns:gml=\"http://www.opengis.net/gml\"\n");
      CT::printfconcat(resultXML, "          xmlns:xlink=\"http://www.w3.org/1999/xlink\"\n");
      CT::printfconcat(resultXML, "          xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n");

      if (getFeatureInfoResultList.size() == 0) {
        CDBError("Query returned no results");
        return 1;
      } else {
        for (size_t j = 0; j < getFeatureInfoResultList.size(); j++) {
          GetFeatureInfoResult *g = &(getFeatureInfoResultList.at(j));
          auto layerName = CT::replace(CT::replace(CT::replace(g->layerName, ":", "-"), "/", "_"), " ", "_");
          CT::printfconcat(resultXML, "  <gml:featureMember>\n"); //, layerName.c_str());
          CDBDebug("GFI[%lu of %lu] %lu\n", j, getFeatureInfoResultList.size(), g->elements.size());
          for (size_t elNR = 0; elNR < g->elements.size(); elNR++) {
            GFIElement *e = &(g->elements[elNR]);
            std::string featureName = CT::replace(e->feature_name, " ", "_");
            CT::printfconcat(resultXML, "    <%s_feature>\n", featureName.c_str());

            CT::printfconcat(resultXML, "          <gml:pos>%f,%f</gml:pos>\n", g->lon_coordinate, g->lat_coordinate);
            CT::printfconcat(resultXML, "      <gml:location>\n");

            CT::printfconcat(resultXML, "        <gml:Point srsName=\"EPSG:4326\">\n");
            CT::printfconcat(resultXML, "          <gml:pos>%f,%f</gml:pos>\n", g->lon_coordinate, g->lat_coordinate);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            if (srvParam->geoParams.crs != "EPSG:4326") {
              CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", srvParam->geoParams.crs.c_str());
              CT::printfconcat(resultXML, "          <gml:pos>%f %f</gml:pos>\n", g->x_imageCoordinate, g->y_imageCoordinate);
              CT::printfconcat(resultXML, "        </gml:Point>\n");
            }

            CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", "raster:coordinates");
            CT::printfconcat(resultXML, "          <gml:pos>%f %f</gml:pos>\n", g->x_rasterCoordinate, g->y_rasterCoordinate);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", "raster:xyindices");
            CT::printfconcat(resultXML, "          <gml:pos>%d %d</gml:pos>\n", g->x_rasterIndex, g->y_rasterIndex);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            CT::printfconcat(resultXML, "      </gml:location>\n");
            CT::printfconcat(resultXML, "      <FeatureName>%s</FeatureName>\n", featureName.c_str());
            CT::printfconcat(resultXML, "      <StandardName>%s</StandardName>\n", e->standard_name.c_str());
            CT::printfconcat(resultXML, "      <LongName>%s</LongName>\n", e->long_name.c_str());
            CT::printfconcat(resultXML, "      <VarName>%s</VarName>\n", e->var_name.c_str());
            CT::printfconcat(resultXML, "      <Value units=\"%s\">%s</Value>\n", e->units.c_str(), e->value.c_str());
            for (size_t d = 0; d < e->cdfDims.size(); d++) {
              CT::printfconcat(resultXML, "      <Dimension name=\"%s\" index=\"%lu\">%s</Dimension>\n", e->dataSource->requiredDims[d].name.c_str(), e->cdfDims.at(d).index,
                               e->cdfDims.at(d).value.c_str());
            }

            CT::printfconcat(resultXML, "    </%s_feature>\n", featureName.c_str());
          }
          CT::printfconcat(resultXML, "  </gml:featureMember>\n"); //, layerName.c_str());
        }
      }
      CT::printfconcat(resultXML, " </FeatureCollection>\n");
      resetErrors();
      printf("%s", resultXML.c_str());
    } /* End of applicationvndogcgml */

    if (resultFormat == textxml) {
      CDBDebug("CREATING XML");
      std::string resultXML = CT::printf("%s%c%c\n", "Content-Type:text/xml", 13, 10);
      CT::printfconcat(resultXML, "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n");
      CT::printfconcat(resultXML, " <GMLOutput\n");
      CT::printfconcat(resultXML, "          xmlns:gml=\"http://www.opengis.net/gml\"\n");
      CT::printfconcat(resultXML, "          xmlns:xlink=\"http://www.w3.org/1999/xlink\"\n");
      CT::printfconcat(resultXML, "          xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">\n");

      if (getFeatureInfoResultList.size() == 0) {
        CDBError("Query returned no results");
        return 1;
      } else {
        for (size_t j = 0; j < getFeatureInfoResultList.size(); j++) {
          GetFeatureInfoResult *g = &(getFeatureInfoResultList[j]);
          auto layerName = CT::replace(CT::replace(CT::replace(g->layerName, ":", "-"), "/", "_"), " ", "_");

          CT::printfconcat(resultXML, "  <%s_layer>\n", layerName.c_str());
          CDBDebug("GFI[%lu of %lu] %lu\n", j, getFeatureInfoResultList.size(), g->elements.size());
          for (size_t elNR = 0; elNR < g->elements.size(); elNR++) {
            GFIElement *e = &(g->elements[elNR]);
            std::string featureName = CT::replace(e->feature_name, " ", "_");
            CT::printfconcat(resultXML, "    <%s_feature>\n", featureName.c_str());
            CT::printfconcat(resultXML, "      <gml:location>\n");

            CT::printfconcat(resultXML, "        <gml:Point srsName=\"EPSG:4326\">\n");
            CT::printfconcat(resultXML, "          <gml:pos>%f,%f</gml:pos>\n", g->lon_coordinate, g->lat_coordinate);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            if (srvParam->geoParams.crs != "EPSG:4326") {
              CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", srvParam->geoParams.crs.c_str());
              CT::printfconcat(resultXML, "          <gml:pos>%f %f</gml:pos>\n", g->x_imageCoordinate, g->y_imageCoordinate);
              CT::printfconcat(resultXML, "        </gml:Point>\n");
            }
            CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", "raster:coordinates");
            CT::printfconcat(resultXML, "          <gml:pos>%f %f</gml:pos>\n", g->x_rasterCoordinate, g->y_rasterCoordinate);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            CT::printfconcat(resultXML, "        <gml:Point srsName=\"%s\">\n", "raster:xyindices");
            CT::printfconcat(resultXML, "          <gml:pos>%d %d</gml:pos>\n", g->x_rasterIndex, g->y_rasterIndex);
            CT::printfconcat(resultXML, "        </gml:Point>\n");

            CT::printfconcat(resultXML, "      </gml:location>\n");
            CT::printfconcat(resultXML, "      <FeatureName>%s</FeatureName>\n", featureName.c_str());
            CT::printfconcat(resultXML, "      <StandardName>%s</StandardName>\n", e->standard_name.c_str());
            CT::printfconcat(resultXML, "      <LongName>%s</LongName>\n", e->long_name.c_str());
            CT::printfconcat(resultXML, "      <VarName>%s</VarName>\n", e->var_name.c_str());
            CT::printfconcat(resultXML, "      <Value units=\"%s\">%s</Value>\n", e->units.c_str(), e->value.c_str());
            for (size_t d = 0; d < e->cdfDims.size(); d++) {
              CT::printfconcat(resultXML, "      <Dimension name=\"%s\" index=\"%lu\">%s</Dimension>\n", e->dataSource->requiredDims[d].name.c_str(), e->cdfDims.at(d).index,
                               e->cdfDims.at(d).value.c_str());
            }

            CT::printfconcat(resultXML, "    </%s_feature>\n", featureName.c_str());
          }
          CT::printfconcat(resultXML, "  </%s_layer>\n", layerName.c_str());
        }
      }
      CT::printfconcat(resultXML, " </GMLOutput>\n");
      resetErrors();
      printf("%s", resultXML.c_str());

    } /* End of text/xml */

    if (resultFormat == json) {
      std::string resultJSON;
      if (srvParam->JSONP.length() == 0) {
        CDBDebug("CREATING JSON");
        resultJSON = CT::printf("%s%s%c%c\n", "Content-Type: application/json", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
      } else {
        CDBDebug("CREATING JSONP %s", srvParam->JSONP.c_str());
        resultJSON = CT::printf("%s%s%c%c\n", "Content-Type: application/javascript", srvParam->getResponseHeaders(CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE).c_str(), 13, 10);
      }

      CXMLParser::XMLElement rootElement;

      rootElement.setName("root");

      for (size_t j = 0; j < getFeatureInfoResultList.size(); j++) {
        GetFeatureInfoResult *g = &(getFeatureInfoResultList[j]);

        // Find out number of different features in getFeatureInfoResultList[j]
        std::vector<std::string> features;

        for (size_t elNr = 0; elNr < g->elements.size(); elNr++) {
          GFIElement &element = g->elements[elNr];
          bool featureNameFound = false;
          for (size_t jj = 0; jj < features.size(); jj++) {
            if (features[jj] == element.feature_name) {
              featureNameFound = true;
              break;
            }
          }
          if (!featureNameFound) {
            features.push_back(element.feature_name.c_str());
          } else {
            break;
          }
        }
        int nrFeatures = features.size();

        // Find available dimensions

        GFIElement *e = &(g->elements[0]);

        int nrDims = e->cdfDims.size();
        std::vector<int> dimLookup(nrDims); // position of each dimension in cdfDims.dimensions
        int timeDimIndex = -1;
        int endIndex = nrDims - 1;
        for (int j = 0; j < nrDims; j++) {
          dimLookup[j] = j;
          if (timeDimIndex == -1 && isOGCTimeDim(e->cdfDims.at(j))) {
            timeDimIndex = j;
          }
        }

        if (timeDimIndex != -1) {
          if (timeDimIndex != endIndex) {
            int a = dimLookup[timeDimIndex];
            int b = dimLookup[endIndex];
            dimLookup[timeDimIndex] = b;
            dimLookup[endIndex] = a;
          }
        }

        for (int feat = 0; feat < nrFeatures; feat++) {
          GFIElement *e = &(g->elements[feat]);
          auto &paramElement = rootElement.add("param");
          paramElement.add("name", e->var_name);
          paramElement.add("layername", g->layerName);
          paramElement.add("variablename", e->var_name);
          paramElement.add("standard_name", e->standard_name);
          paramElement.add("feature_name", e->feature_name);
          paramElement.add("units", e->units);
          auto &point = paramElement.add("point");
          point.add("SRS", "EPSG:4326");
          point.add("coords", CT::printf("%f,%f", g->lon_coordinate, g->lat_coordinate));
          for (size_t d = 0; d < e->cdfDims.size() && int(d) < nrDims; d++) {
            paramElement.add("dims", e->dataSource->requiredDims[dimLookup[d]].name);
          }

          // Build datamap
          std::map<std::string, std::string> dataMap;
          for (size_t elNR = feat; elNR < g->elements.size(); elNR += nrFeatures) {
            GFIElement *e = &(g->elements[elNR]);
            std::string dimString;
            for (size_t d = 0; d < e->cdfDims.size(); d++) {
              CT::printfconcat(dimString, "%s,", e->cdfDims.at(dimLookup[d]).value.c_str());
            }
            dataMap[dimString] = e->value;
          }

          auto &data = paramElement.add("data");
          for (auto dataMapIter = dataMap.begin(); dataMapIter != dataMap.end(); ++dataMapIter) {
            auto nestedData = &data;
            // Loop trough the dim values and make a nested structure
            for (const auto &dimValue: CT::split(dataMapIter->first, ",")) {
              auto it = std::find_if(nestedData->xmlElements.begin(), nestedData->xmlElements.end(), [&dimValue](CXMLParser::XMLElement &element) { return element.name == dimValue; });
              nestedData = it == nestedData->xmlElements.end() ? &(nestedData->add(dimValue)) : &(*it); // Check if we have this already or if we have to make a new
            }
            nestedData->value = dataMapIter->second; // Assign value
          }
        }
      }

      resetErrors();
      if (srvParam->JSONP.length() == 0) {
        resultJSON += xmlListToJSON(rootElement.getList("param"), CXMLPARSER_JSONMODE_STANDARD);
      } else {
        resultJSON += srvParam->JSONP.c_str();
        resultJSON += "(";
        resultJSON += xmlListToJSON(rootElement.getList("param"), CXMLPARSER_JSONMODE_STANDARD);
        resultJSON += ");";
      }
      printf("%s", resultJSON.c_str());

    } /* End of json */

    getFeatureInfoResultList.clear();
  } /* End of getfeatureInfo */
  if (srvParam->requestType != REQUEST_WMS_GETMAP && srvParam->requestType != REQUEST_WMS_GETLEGENDGRAPHIC) return 0;

  // Output WMS getmap results
  if (errorsOccured()) {

    CREPORT_ERROR_NODOC(std::string("Error occured during image data writing"), CReportMessage::Categories::GENERAL);
    return 1;
  }

  StopWatch_Measure("Drawing finished, start printing image");

  // Static image
  int status = 1;

  std::string cacheControl = srvParam->getResponseHeaders(srvParam->getCacheControlOption());
  if (srvParam->imageFormat == IMAGEFORMAT_IMAGEPNG8) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Creating 8 bit png with alpha");
    }
    printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
    status = drawImage.printImagePng8(true);
  } else if (srvParam->imageFormat == IMAGEFORMAT_IMAGEPNG8_NOALPHA) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Creating 8 bit png without alpha");
    }
    printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
    status = drawImage.printImagePng8(false);
  } else if (srvParam->imageFormat == IMAGEFORMAT_IMAGEPNG24) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Creating 24 bit png");
    }
    printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
    status = drawImage.printImagePng24();
  } else if (srvParam->imageFormat == IMAGEFORMAT_IMAGEPNG32) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Creating 32 bit png");
    }
    printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
    status = drawImage.printImagePng32();
  } else if (srvParam->imageFormat == IMAGEFORMAT_IMAGEWEBP) {
    if (CIMAGEDATAWRITER_DEBUG) {
      CDBDebug("Creating webp");
    }
    printf("%s%s%c%c\n", "Content-Type:image/webp", cacheControl.c_str(), 13, 10);

    int webPQuality = srvParam->imageQuality;
    if (!srvParam->Format.empty()) {
      /* Support setting quality via wms format parameter, e.g. format=image/webp;90& */
      auto s = CT::split(srvParam->Format, ";");
      if (s.size() > 1) {
        int q = atoi(s[1].c_str());
        if (q >= 0 && q <= 100) {
          webPQuality = q;
        }
      }
    }
    CDBDebug("Creating 32 bit webp quality = %d", webPQuality);
    status = drawImage.printImageWebP32(webPQuality);
  } else {
    printf("%s%s%c%c\n", "Content-Type:image/png", cacheControl.c_str(), 13, 10);
    status = drawImage.printImagePng8(true);
  }

  StopWatch_Measure("Image printed");
  if (status != 0) {
    CDBError("Errors occured during image printing");
  }
  return status;
}
float CImageDataWriter::getValueForColorIndex(CDataSource *dataSource, int index) {

  CStyleConfiguration *styleConfiguration = dataSource->getStyle();
  if (styleConfiguration->legendScale != styleConfiguration->legendScale || styleConfiguration->legendScale == INFINITY || styleConfiguration->legendScale == NAN ||
      styleConfiguration->legendScale == 0.0 || styleConfiguration->legendScale == -INFINITY || styleConfiguration->legendOffset != styleConfiguration->legendOffset ||
      styleConfiguration->legendOffset == INFINITY || styleConfiguration->legendOffset == NAN || styleConfiguration->legendOffset == -INFINITY) {
    styleConfiguration->legendScale = 240.0;
    styleConfiguration->legendOffset = 0;
  }

  float v = index;
  v -= styleConfiguration->legendOffset;
  v /= styleConfiguration->legendScale;
  if (styleConfiguration->legendLog != 0) {
    v = pow(styleConfiguration->legendLog, v);
  }
  return v;
}
int CImageDataWriter::getColorIndexForValue(CDataSource *dataSource, float value) {
  CStyleConfiguration *styleConfiguration = dataSource->getStyle();
  float val = value;
  if (styleConfiguration->legendLog != 0) val = log10(val + .000001) / log10(styleConfiguration->legendLog);
  val *= styleConfiguration->legendScale;
  val += styleConfiguration->legendOffset;
  if (val >= 239)
    val = 239;
  else if (val < 0)
    val = 0;
  return int(val);
}

CColor CImageDataWriter::getPixelColorForValue(CDataSource *dataSource, float val) {
  bool isNodata = false;

  CColor color;
  if (dataSource->getFirstAvailableDataObject()->hasNodataValue) {
    if (val == float(dataSource->getFirstAvailableDataObject()->dfNodataValue)) isNodata = true;
    if (!(val == val)) isNodata = true;
  }
  if (!isNodata) {
    CStyleConfiguration *styleConfiguration = dataSource->getStyle();
    for (size_t j = 0; j < styleConfiguration->shadeIntervals.size(); j++) {
      const auto &shadeInterval = styleConfiguration->shadeIntervals[j];
      if (!std::isnan(shadeInterval.attr.min) && !std::isnan(shadeInterval.attr.max)) {
        if ((val >= shadeInterval.attr.min) && (val < shadeInterval.attr.max)) {
          return CColor(shadeInterval.attr.fillcolor.c_str());
        }
      }
    }
  }
  return color;
}

int CImageDataWriter::createLegend(CDataSource *dataSource, CDrawImage *legendImage) { return CCreateLegend::createLegend(dataSource, legendImage); }

int CImageDataWriter::createLegend(CDataSource *dataSource, CDrawImage *legendImage, bool rotate) { return CCreateLegend::createLegend(dataSource, legendImage, rotate); }

int CImageDataWriter::createScaleBar(GeoParameters &geoParams, CDrawImage *scaleBarImage, float scaling) { return CCreateScaleBar::createScaleBar(scaleBarImage, geoParams, scaling); }
