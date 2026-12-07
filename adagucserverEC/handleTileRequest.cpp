#include "CDataSource.h"
#include "CImageWarper.h"
#include "CDBFactory.h"
#include "handleTileRequest.h"
#include "Types/LayerMetadataType.h"
#include "utils/LayerMetadataStore.h"
#include "utils/CRequestUtils.h"
#include "CDebugger.h"
#include "CTString.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <vector>

#define DEFAULT_MAX_TILES_IN_IMAGE 16

LayerMetadata getLayerMetadataFromDb(CDataSource *dataSource) {
  // The grid of the source data. Tiles have the same projection, and cells which are a multiple of the cells of this grid.
  MetadataLayer metadataLayer;
  metadataLayer.layer = dataSource->cfgLayer;
  metadataLayer.dataSource = dataSource;
  metadataLayer.srvParams = dataSource->srvParams;
  metadataLayer.readFromDb = true;
  loadLayerMetadataStructFromMetadataDb(&metadataLayer);
  return metadataLayer.layerMetadata;
}

int estimateNrOfTargetTiles(CDataSource *dataSource) {
  // Estimate number of needed target tiles to match number of grid cells in source and destination
  auto srvParam = dataSource->srvParams;
  auto tileSettings = dataSource->cfgLayer->TileSettings[0];
  int targetNrOfTilesX = floor((srvParam->geoParams.width / atoi(tileSettings.attr.tilewidthpx.c_str())) + 0.0) + 2;
  int targetNrOfTilesY = floor((srvParam->geoParams.height / atoi(tileSettings.attr.tileheightpx.c_str())) + 0.0) + 2;
  return targetNrOfTilesX * targetNrOfTilesY;
}

bool isPointRequest(const CServerParams *srvParam) {
  // GetPointValue, as used by the EDR position query, asks for one location: its bounding box has no size.
  const auto &bbox = srvParam->geoParams.bbox;
  return srvParam->dFound_BBOX && bbox.left == bbox.right && bbox.bottom == bbox.top;
}

std::optional<f8box> reprojectExtent(CImageWarper &warper, f8box inputbox) {
  // A grid of (numSteps + 1) * (numSteps + 1) points, including the edges of the box, is used to determine the new extent.
  // Points which cannot be projected are left out, like the points outside the earth disk of a geostationary satellite.
  const int numSteps = 25;
  std::optional<f8box> outputbox;
  for (int stepY = 0; stepY <= numSteps; stepY++) {
    for (int stepX = 0; stepX <= numSteps; stepX++) {
      f8point point = {.x = inputbox.left + (inputbox.right - inputbox.left) * stepX / numSteps, .y = inputbox.bottom + (inputbox.top - inputbox.bottom) * stepY / numSteps};
      if (warper.reprojpoint(point) != 0 || !std::isfinite(point.x) || !std::isfinite(point.y)) {
        continue;
      }
      if (!outputbox.has_value()) {
        outputbox = f8box{.left = point.x, .bottom = point.y, .right = point.x, .top = point.y};
      } else {
        outputbox->left = std::min(outputbox->left, point.x);
        outputbox->bottom = std::min(outputbox->bottom, point.y);
        outputbox->right = std::max(outputbox->right, point.x);
        outputbox->top = std::max(outputbox->top, point.y);
      }
    }
  }
  return outputbox;
}

double findCellSizeInSourceCells(CImageWarper &warper, f8box inputbox, double cellSizeX, double cellSizeY, double sourceCellSizeX, double sourceCellSizeY) {
  if (sourceCellSizeX == 0 || sourceCellSizeY == 0) {
    return 0;
  }
  // The size differs over the grid when the requested grid has another projection than the source grid: take the median of a lattice of points.
  const int numSteps = 16;
  std::vector<double> sizes;
  auto project = [&warper](f8point &point) { return warper.reprojpoint(point) == 0 && std::isfinite(point.x) && std::isfinite(point.y); };
  for (int stepY = 0; stepY < numSteps; stepY++) {
    for (int stepX = 0; stepX < numSteps; stepX++) {
      f8point origin = {.x = inputbox.left + (inputbox.right - inputbox.left) * (stepX + 0.5) / numSteps, .y = inputbox.bottom + (inputbox.top - inputbox.bottom) * (stepY + 0.5) / numSteps};
      f8point nextInX = {.x = origin.x + cellSizeX, .y = origin.y};
      f8point nextInY = {.x = origin.x, .y = origin.y + cellSizeY};
      if (!project(origin) || !project(nextInX) || !project(nextInY)) {
        continue;
      }
      double sizeOfCellInX = std::hypot((nextInX.x - origin.x) / sourceCellSizeX, (nextInX.y - origin.y) / sourceCellSizeY);
      double sizeOfCellInY = std::hypot((nextInY.x - origin.x) / sourceCellSizeX, (nextInY.y - origin.y) / sourceCellSizeY);
      sizes.push_back(std::min(sizeOfCellInX, sizeOfCellInY));
    }
  }
  if (sizes.empty()) {
    return 0;
  }
  auto median = sizes.begin() + sizes.size() / 2;
  std::nth_element(sizes.begin(), median, sizes.end());
  return *median;
}

int findTilingLevelForCellSize(double cellSizeInSourceCells) {
  // Level 1 has the cells of the source grid, each next level has cells which are twice as large, see makeTileSet in CCreateTiles.cpp.
  if (!(cellSizeInSourceCells >= 2)) {
    return 1;
  }
  // The small margin keeps cells of exactly 2, 4, 8.. source cells on their own level, despite rounding in the reprojection.
  return std::min(int(floor(log2(cellSizeInSourceCells * 1.001))) + 1, 31);
}

int findTilingLevelForNumberOfTiles(const std::map<int, int> &numTilesPerLevel, int targetNrOfTiles) {
  // The level with the number of tiles closest to targetNrOfTiles. If levels have an equal amount of tiles, the lowest level is taken.
  int tilingLevel = numTilesPerLevel.begin()->first;
  int smallestDifference = std::abs(targetNrOfTiles - numTilesPerLevel.begin()->second);
  for (const auto &[level, numTiles]: numTilesPerLevel) {
    int difference = std::abs(targetNrOfTiles - numTiles);
    if (difference < smallestDifference) {
      smallestDifference = difference;
      tilingLevel = level;
    }
  }
  return tilingLevel;
}

int findTilingLevelForResolution(const std::map<int, int> &numTilesPerLevel, int wantedLevel, size_t maxTilesInImage) {
  // The coarsest level which still has the wanted resolution, or the finest level there is
  auto found = numTilesPerLevel.begin();
  for (auto it = numTilesPerLevel.begin(); it != numTilesPerLevel.end(); ++it) {
    if (it->first <= wantedLevel) {
      found = it;
    }
  }
  // Too many tiles would leave holes in the grid: a coarser level fills it completely, with a lower resolution.
  while (size_t(found->second) > maxTilesInImage && std::next(found) != numTilesPerLevel.end()) {
    ++found;
  }
  return found->first;
}

/**
 * The tiling level for a WCS GetCoverage request, as used by the EDR cube query. The level follows from the resolution of the requested
 * grid. Without WIDTH and HEIGHT or RESX and RESY the resolution of the source grid is asked for.
 */
static int findTilingLevelForCoverage(CDataSource *dataSource, CImageWarper &warper, f8box inputbox, const LayerMetadata &sourceGrid, const std::map<int, int> &numTilesPerLevel,
                                      size_t maxTilesInImage) {
  auto srvParam = dataSource->srvParams;
  double cellSizeX = 0, cellSizeY = 0;
  if (srvParam->dfResX != 0 && srvParam->dfResY != 0) {
    cellSizeX = fabs(srvParam->dfResX);
    cellSizeY = fabs(srvParam->dfResY);
  } else if (srvParam->dFound_WidthOrHeight && srvParam->geoParams.width > 0 && srvParam->geoParams.height > 0) {
    cellSizeX = fabs(inputbox.right - inputbox.left) / srvParam->geoParams.width;
    cellSizeY = fabs(inputbox.top - inputbox.bottom) / srvParam->geoParams.height;
  }
  int wantedLevel = 1;
  if (cellSizeX > 0 && cellSizeY > 0) {
    wantedLevel = findTilingLevelForCellSize(findCellSizeInSourceCells(warper, inputbox, cellSizeX, cellSizeY, sourceGrid.cellsizeX, sourceGrid.cellsizeY));
  }
  return findTilingLevelForResolution(numTilesPerLevel, wantedLevel, maxTilesInImage);
}

CDBStore::Store *handleTileRequest(CDataSource *dataSource) {
  auto srvParam = dataSource->srvParams;
  auto tileSettings = dataSource->cfgLayer->TileSettings[0];
  auto db = CDBFactory::getDBAdapter(srvParam->cfg);
  bool tileSettingsDebug = tileSettings.attr.debug == "true";
  size_t maxTilesInImage = !tileSettings.attr.maxtilesinimage.empty() ? atoi(tileSettings.attr.maxtilesinimage.c_str()) : DEFAULT_MAX_TILES_IN_IMAGE;

  // Estimate number of needed target tiles to match number of grid cells in source and destination
  int targetNrOfTiles = estimateNrOfTargetTiles(dataSource);

  // Obtain same proj string as base datasource
  const LayerMetadata sourceGrid = getLayerMetadataFromDb(dataSource);
  const std::string &tileprojection = sourceGrid.projstring;

  // Obtain requested bbox
  f8box inputbox;
  if (!srvParam->dFound_BBOX) {
    // If no serverbbox was given, set a default based on tileinfo from the db.
    try {
      inputbox = db->getExtent(dataSource);
      srvParam->geoParams.bbox = inputbox;
      srvParam->geoParams.crs = tileprojection;
    } catch (int e) {
    }
  } else {
    inputbox = srvParam->geoParams.bbox;
  }

  CImageWarper warper;
  if (warper.init(tileprojection.c_str(), srvParam->geoParams.crs.c_str(), &srvParam->cfg->Projection) != 0) {
    CDBError("Unable to init projection");
    throw __LINE__;
  }

  // Count the tiles within given domain by nativeViewPortBBOX for all tiling levels
  auto nativeViewPortBBOX = reprojectExtent(warper, inputbox);
  dataSource->queryLevel = -1; // All tiles
  std::map<int, int> numTilesPerLevel;
  if (nativeViewPortBBOX.has_value()) {
    dataSource->nativeViewPortBBOX = nativeViewPortBBOX.value();
    dataSource->queryBBOX = true;
    // Tiles are counted once, also when they are there for many time steps: the tiling level must not depend on the number of time steps in the request.
    numTilesPerLevel = db->getNumberOfTilesPerTilingLevel(dataSource);
  } else {
    CDBDebug("The requested bounding box is outside the projection of the tiles");
  }
  const bool pointRequest = isPointRequest(srvParam);
  bool isOutsideOfTiles = false;
  if (numTilesPerLevel.empty() && srvParam->requestType == REQUEST_WCS_GETCOVERAGE) {
    // There are no tiles outside the data. A grid there has no values, as for data which is not tiled: one tile is read to make that grid.
    isOutsideOfTiles = true;
    dataSource->queryBBOX = false;
    numTilesPerLevel = db->getNumberOfTilesPerTilingLevel(dataSource);
  }
  if (numTilesPerLevel.empty()) {
    CDBError("No tiles found");
    return nullptr;
  }

  // Level 0 is the source data which is not tiled, it is only used when there are no tiled versions.
  std::map<int, int> numTilesPerTiledLevel;
  for (const auto &[level, numTiles]: numTilesPerLevel) {
    if (level > 0) {
      numTilesPerTiledLevel[level] = numTiles;
    }
  }

  if (numTilesPerTiledLevel.empty()) {
    dataSource->queryLevel = numTilesPerLevel.begin()->first;
  } else if (pointRequest || isOutsideOfTiles) {
    // The value of a location is read from the finest tiles, these have the values of the source grid. A grid outside the tiles gets the resolution of the source grid.
    dataSource->queryLevel = numTilesPerTiledLevel.begin()->first;
  } else if (srvParam->requestType == REQUEST_WCS_GETCOVERAGE) {
    dataSource->queryLevel = findTilingLevelForCoverage(dataSource, warper, inputbox, sourceGrid, numTilesPerTiledLevel, maxTilesInImage);
  } else {
    dataSource->queryLevel = findTilingLevelForNumberOfTiles(numTilesPerTiledLevel, targetNrOfTiles);
  }

  // Query the tiles of this level. The limit on the number of dimension values, like time steps, is the same as for data which is not tiled.
  int numTilesInLevel = numTilesPerLevel[dataSource->queryLevel];
  auto store = db->getFilesAndIndicesForDimensions(dataSource, getMaxQueryLimit(*dataSource) * std::max(numTilesInLevel, 1), true);
  // The files are tiles, also when they were found without the viewport
  dataSource->queryBBOX = true;
  if (store == nullptr || store->records.size() == 0) {
    CDBError("No tiles found");
    delete store;
    return nullptr;
  }

  // Make sure that there are not too many tiles in one image or grid. This is counted for each combination of dimension values:
  // a time series is not cut off. One tile has the value of a location, also when the location is on the edge of two tiles.
  size_t maxTilesForDimensionValues = pointRequest || isOutsideOfTiles ? 1 : maxTilesInImage;
  std::map<std::string, size_t> numTilesForDimensionValues;
  std::vector<CDBStore::Record> filteredRecords;
  for (const auto &record: store->records) {
    std::string dimensionValues;
    for (size_t i = 0; i < dataSource->requiredDims.size(); i++) {
      dimensionValues += record.get(1 + i * 2) + "\n";
    }
    if (numTilesForDimensionValues[dimensionValues] < maxTilesForDimensionValues) {
      numTilesForDimensionValues[dimensionValues]++;
      filteredRecords.push_back(record);
    }
  }

  // Assign the filtered records
  store->records = filteredRecords;

  if (tileSettingsDebug) {
    srvParam->mapTitle = CT::printf("level %d, tiles %lu targetNrOfTiles %d", dataSource->queryLevel, store->records.size(), targetNrOfTiles);
  }

  // Return the store for CRequest.
  return store;
}
