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

#include "CImgWarpGeneric.h"
#include <cmath>
#include "./GenericDataWarper/GDWDrawFunctionSettings.h"
#include "CGenericDataWarper.h"
#include <CImageOperators/drawContour.h>
#include <CImageOperators/smoothRasterField.h>
#include <string>
#include <vector>
#include "CCDFTypes.h"
#include "CDataSource.h"
#include "CDrawImage.h"
#include "CImageWarper.h"
#include "GenericDataWarper/GDWDrawFunctionSettings.h"
#include "Types/CPointTypes.h"
#include "Types/GeoParameters.h"
#include "CDrawFunction.h"
#include "CStopWatch.h"

// Stores the sampled value in the destination grid and, unless drawgrid is off, paints its legend color.
// Shared by the nearest and bilinear draw functions below, which only differ in how they sample value.
template <typename V>
void writeDestinationPixel(int x, int y, V value, GDWState &warperState, GDWDrawFunctionSettings &settings, MemoizationForDeterminePixelColorFromValue &memo) {
  ((float *)settings.destinationGrid)[x + y * warperState.destGridWidth] = value;
  if (!settings.drawgrid) return;
  auto colorIndex = memoizedDeterminePixelColorFromValue(value, &settings, memo);
  if (colorIndex.a > 0) {
    settings.drawImage->setPixel(x, y, colorIndex);
  } else if (colorIndex.r > 0 || colorIndex.g > 0 || colorIndex.b > 0) {
    // Deliberately transparent interval color (RGB set, alpha=0): force-erase.
    settings.drawImage->setPixelTrueColorOverWrite(x, y, colorIndex.r, colorIndex.g, colorIndex.b, colorIndex.a);
  }
}

template <typename T>
void warpImageNearestFunction(int x, int y, T value, GDWState &warperState, GDWDrawFunctionSettings &settings, MemoizationForDeterminePixelColorFromValue &memo) {
  if (x < 0 || y < 0 || x >= warperState.destGridWidth || y >= warperState.destGridHeight) return;
  if ((settings.hasNodataValue && ((value) == (T)settings.dfNodataValue)) || std::isnan(value)) return;

  if (settings.smoothingFiter > 0) {
    value = smoothingAtLocation(warperState.sourceIndexX, warperState.sourceIndexY, (T *)warperState.sourceGrid, warperState, settings);
  }
  writeDestinationPixel(x, y, value, warperState, settings, memo);
};

template <typename T>
void warpImageBilinearFunction(int x, int y, T val, GDWState &warperState, GDWDrawFunctionSettings &settings, MemoizationForDeterminePixelColorFromValue &memo) {
  if (x < 0 || y < 0 || x >= warperState.destGridWidth || y >= warperState.destGridHeight) return;

  if (settings.hasNodataValue) {
    if ((val) == (T)settings.dfNodataValue) return;
  }

  if (std::isnan(val)) return;

  T *sourceData = (T *)warperState.sourceGrid;

  size_t sourceDataPX = warperState.sourceIndexX;
  size_t sourceDataPY = warperState.sourceIndexY;
  size_t sourceDataWidth = warperState.sourceGridWidth;
  size_t sourceDataHeight = warperState.sourceGridHeight;

  if (warperState.hasSharedBoundaryLR == false) {
    if (sourceDataPX >= sourceDataWidth - 1) return;
  }

  if (sourceDataPY >= sourceDataHeight - 1) return;

  T values[2][2] = {{0, 0}, {0, 0}};

  const auto x0 = sourceDataPX;
  const auto x1 = sourceDataPX + 1 == sourceDataWidth ? size_t{0} : sourceDataPX + 1;
  const auto y0 = sourceDataPY;
  const auto y1 = sourceDataPY + 1;

  if (settings.smoothingFiter > 0) {
    values[0][0] = smoothingAtLocation(x0, y0, sourceData, warperState, settings);
    values[1][0] = smoothingAtLocation(x1, y0, sourceData, warperState, settings);
    values[0][1] = smoothingAtLocation(x0, y1, sourceData, warperState, settings);
    values[1][1] = smoothingAtLocation(x1, y1, sourceData, warperState, settings);
  } else {
    values[0][0] = sourceData[x0 + y0 * sourceDataWidth];
    values[1][0] = sourceData[x1 + y0 * sourceDataWidth];
    values[0][1] = sourceData[x0 + y1 * sourceDataWidth];
    values[1][1] = sourceData[x1 + y1 * sourceDataWidth];
  }

  // Reject the whole quad if any corner is nodata/NaN, like CImgWarpBilinear used to.
  for (const auto &row: values) {
    for (const T &cornerValue: row) {
      if ((settings.hasNodataValue && cornerValue == (T)settings.dfNodataValue) || std::isnan(cornerValue)) return;
    }
  }

  // Between two values a and b: a + t * (b - a), which is exactly a when a and b are the same. With (1 - t) * a + t * b it is a
  // with a rounding error, a little above a for one pixel and a little below it for the next. On a flat part of the data that is
  // exactly a contour level, like the air pressure at a model level high in the atmosphere, that gave small dashes and loops of
  // that contour line all over the flat part.
  const double dx = warperState.sourceTileDx;
  const double dy = warperState.sourceTileDy;
  const double v00 = values[0][0], v10 = values[1][0], v01 = values[0][1], v11 = values[1][1];
  const double gx1 = v00 + dx * (v10 - v00);
  const double gx2 = v01 + dx * (v11 - v01);
  float bilValue = gx1 + dy * (gx2 - gx1);
  writeDestinationPixel(x, y, bilValue, warperState, settings, memo);
};

template <typename T>
void warpImageRenderBorders(int x, int y, T val, GDWState &warperState, GDWDrawFunctionSettings &settings, MemoizationForDeterminePixelColorFromValue &memo) {
  if (x < 0 || y < 0 || x >= warperState.destGridWidth || y >= warperState.destGridHeight) return;

  if (settings.hasNodataValue) {
    if ((val) == (T)settings.dfNodataValue) return;
  }

  if (std::isnan(val)) return;

  size_t sourceDataPX = warperState.sourceIndexX;
  size_t sourceDataPY = warperState.sourceIndexY;
  size_t sourceDataWidth = warperState.sourceGridWidth;
  size_t sourceDataHeight = warperState.sourceGridHeight;

  if (sourceDataPY > sourceDataHeight - 1) return;
  if (sourceDataPX > sourceDataWidth - 1) return;
  float value = 0;

  if (warperState.sourceIndexX == 0) {
    value = 2;
  }
  if (warperState.sourceIndexY == 0) {
    value = 3;
  }
  if (warperState.sourceIndexX == (int)warperState.sourceGridWidth - 1) {
    value = 4;
  }
  if (warperState.sourceIndexY == (int)warperState.sourceGridHeight - 1) {
    value = 5;
  }

  if (x >= 0 && y >= 0 && x < (int)warperState.destGridWidth && y < (int)warperState.destGridHeight) {
    float dx = warperState.sourceTileDx;
    float dy = warperState.sourceTileDy;
    if (dx <= .02 || dy <= .02 || dx >= 0.98 || dy >= 0.98) {
      value = 1;
    }
  }

  ((float *)settings.destinationGrid)[x + y * warperState.destGridWidth] = value;
  auto colorIndex = memoizedDeterminePixelColorFromValue(value, &settings, memo);
  if (colorIndex.a > 0) {
    settings.drawImage->setPixel(x, y, colorIndex);
  }
};

void CImgWarpGeneric::render(CImageWarper *warper, CDataSource *dataSource, CDrawImage *drawImage) {

  bool debug = false;

  CStyleConfiguration *styleConfiguration = dataSource->getStyle();

  GDWDrawFunctionSettings settings = getDrawFunctionSettings(dataSource, drawImage, styleConfiguration);
  MemoizationForDeterminePixelColorFromValue memo; // scoped to this render() call only

  int destDataWidth = drawImage->geoParams.width;
  int destDataHeight = drawImage->geoParams.height;
  size_t numGridElements = destDataWidth * destDataHeight;
  CDF::allocateData(CDF_FLOAT, &settings.destinationGrid, numGridElements);
  CDF::fill(settings.destinationGrid, CDF_FLOAT, settings.dfNodataValue, numGridElements);

  CDFType dataType = dataSource->getFirstAvailableDataObject()->cdfVariable->getType();
  auto *sourceData = dataSource->getFirstAvailableDataObject()->cdfVariable->data;
  GeoParameters sourceGeo;
  sourceGeo.width = dataSource->dWidth;
  sourceGeo.height = dataSource->dHeight;
  sourceGeo.bbox = dataSource->dfBBOX;
  sourceGeo.cellsizeX = dataSource->dfCellSizeX;
  sourceGeo.cellsizeY = dataSource->dfCellSizeY;
  sourceGeo.crs = dataSource->nativeProj4;

  GenericDataWarper genericDataWarper;
  GDWArgs args = {.warper = warper, .sourceData = sourceData, .sourceGeoParams = sourceGeo, .destGeoParams = drawImage->geoParams};

  if (!settings.drawgridboxoutline) {
    if (settings.interpolationMethod == InterpolationMethodNearest) {
      if (debug) {
        CDBDebug("Render nearest");
      }
      genericDataWarper.useHalfCellOffset = false;
#define RENDER(CDFTYPE, CPPTYPE)                                                                                                                                                                       \
  if (dataType == CDFTYPE) genericDataWarper.render<CPPTYPE>(args, [&](int x, int y, CPPTYPE val, GDWState &warperState) { return warpImageNearestFunction(x, y, val, warperState, settings, memo); });
      ENUMERATE_OVER_CDFTYPES(RENDER)
#undef RENDER
    }
    if (settings.interpolationMethod == InterpolationMethodBilinear) {
      if (debug) {
        CDBDebug("Render bilinear");
      }
      genericDataWarper.useHalfCellOffset = true;

#define RENDER(CDFTYPE, CPPTYPE)                                                                                                                                                                       \
  if (dataType == CDFTYPE) genericDataWarper.render<CPPTYPE>(args, [&](int x, int y, CPPTYPE val, GDWState &warperState) { return warpImageBilinearFunction(x, y, val, warperState, settings, memo); });
      ENUMERATE_OVER_CDFTYPES(RENDER)
#undef RENDER
    }

    if (settings.shouldDrawContours && styleConfiguration->contourLines.size() > 0) {
      drawContour((float *)settings.destinationGrid, dataSource, drawImage, styleConfiguration);
      StopWatch_Measure("CImgWarpGeneric: done drawContour");
    }
  }

  // Draw grid outlines
  if (settings.drawgridboxoutline) {
    genericDataWarper.useHalfCellOffset = false;

#define RENDER(CDFTYPE, CPPTYPE)                                                                                                                                                                       \
  if (dataType == CDFTYPE) genericDataWarper.render<CPPTYPE>(args, [&](int x, int y, CPPTYPE val, GDWState &warperState) { return warpImageRenderBorders(x, y, val, warperState, settings, memo); });
    ENUMERATE_OVER_CDFTYPES(RENDER)
#undef RENDER
  }
  if (debug) {
    CDBDebug("done");
  }
  free(settings.destinationGrid);
}

int CImgWarpGeneric::set(const char *) { return 0; }
