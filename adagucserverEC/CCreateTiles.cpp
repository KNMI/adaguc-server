#include "CCreateTiles.h"
#include "CDebugger.h"
#include "CDBAdapterPostgreSQL.h"
#include "CDBFactory.h"
#include "CReporter.h"
#include "CNetCDFDataWriter.h"
#include <cdfVariableCache.h>
#include "CAutoConfigure.h"
#include "CDBFileScanner.h"
#include "CDFObjectStore.h"
#include "CTString.h"
#include "CTime.h"
#include <unistd.h>

int CCreateTiles::createTiles(CDataSource *dataSource, int scanFlags) {
  if (dataSource->isConfigured == false) {
    CDBError("Error! dataSource->isConfigured == false");
    return 1;
  }

  if (dataSource->srvParams->cfg == nullptr) {
    CDBError("Error! dataSource->srvParams->cfg not set");
    return 1;
  }

  if (dataSource->cfgLayer->TileSettings.size() != 1) {
    CDBDebug("TileSettings is not set for this layer");
    return 0;
  }
  if (dataSource->cfgLayer->Dimension.size() == 0) {
    if (CAutoConfigure::autoConfigureDimensions(dataSource) != 0) {
      CREPORT_ERROR_NODOC("Unable to configure dimensions automatically", CReportMessage::Categories::GENERAL);
      return 1;
    }
  }
  /* Find all files on disk */
  std::vector<std::string> fileList;
  std::string filter = dataSource->cfgLayer->FilePath[0].attr.filter.c_str();
  std::string tailPath;
  if (scanFlags & CDBFILESCANNER_IGNOREFILTER) {
    filter = "^.*$";
  }
  try {
    fileList = CDBFileScanner::searchFileNames(dataSource->cfgLayer->FilePath[0].elementValue.c_str(), filter.c_str(), tailPath.c_str());
  } catch (int linenr) {
    CDBError("Exception in searchFileNames [%s] [%s] [%s]", dataSource->cfgLayer->FilePath[0].elementValue.c_str(), filter.c_str(), tailPath.c_str());
    return 1;
  }
  if (fileList.size() == 0) {
    CDBError("No files found");
    return 1;
  }

  CDBDebug("Found %lu files", fileList.size());
  for (size_t j = 0; j < fileList.size(); j++) {
    CCreateTiles::createTilesForFile(dataSource, scanFlags, fileList[j].c_str());
  }

  return 0;
}
struct DestinationGrids {
  int level, x, y;
  f8box bbox;
};

std::vector<DestinationGrids> makeTileSet(CDataSource &dataSource) {
  std::vector<DestinationGrids> destinationGrids;
  auto tileSettings = dataSource.cfgLayer->TileSettings[0];
  int desiredWidth = atoi(tileSettings.attr.tilewidthpx.c_str());
  int desiredHeight = atoi(tileSettings.attr.tileheightpx.c_str());
  // Level 0 means no tiles
  // Level 1 is same resolution as source data
  // Level 2 is half the resolution, etc...
  int minLevel = tileSettings.attr.minlevel.empty() ? 1 : atoi(tileSettings.attr.minlevel.c_str());
  int maxLevel = tileSettings.attr.maxlevel.empty() ? 3 : atoi(tileSettings.attr.maxlevel.c_str());
  double cellSizeX = fabs(dataSource.dfCellSizeX);
  double cellSizeY = fabs(dataSource.dfCellSizeY);
  double xminB = std::min(dataSource.dfBBOX[0], dataSource.dfBBOX[2]);
  double yminB = std::min(dataSource.dfBBOX[1], dataSource.dfBBOX[3]);
  for (int level = minLevel; level < (maxLevel + 1); level++) {
    int inc = pow(2, level - 1);
    double newSpanX = desiredWidth * cellSizeX * inc;
    double newSpanY = desiredHeight * cellSizeY * inc;
    // The number of tiles follows from the number of cells: stepping with the span of a tile until the edge of the grid gives, by rounding, a row or column of empty tiles too many.
    int numTilesX = std::max(1, int(ceil(dataSource.dWidth / double(desiredWidth * inc))));
    int numTilesY = std::max(1, int(ceil(dataSource.dHeight / double(desiredHeight * inc))));
    for (int dy = 0; dy < numTilesY; dy++) {
      for (int dx = 0; dx < numTilesX; dx++) {
        double x = xminB + dx * newSpanX;
        double y = yminB + dy * newSpanY;
        destinationGrids.push_back({.level = level, .x = dx, .y = dy, .bbox = {.left = x, .bottom = y, .right = x + newSpanX, .top = y + newSpanY}});
      }
    }
  }
  return destinationGrids;
}

int CCreateTiles::createTilesForFile(CDataSource *baseDataSource, int, std::string fileToTile) {
  if (CT::endsWith(fileToTile, "tile.nc")) {
    return 0;
  }
  if (baseDataSource->cfgLayer->TileSettings.size() != 1) {
    CDBDebug("No tile settings");
    return 1;
  }
  auto srvParam = baseDataSource->srvParams;
  auto tileSettings = baseDataSource->cfgLayer->TileSettings[0];
  auto db = CDBFactory::getDBAdapter(srvParam->cfg);
  auto tableName = db->getTableNameForPathFilterAndDimension(baseDataSource);

  CDataSource *dataSourceToTile = new CDataSource();
  dataSourceToTile->setCFGLayer(baseDataSource->srvParams, baseDataSource->cfgLayer, 0);
  dataSourceToTile->enablePostProcessors = false;
  CDataReader reader;
  reader.silent = true;

  if (dataSourceToTile->getNumTimeSteps() != 0) {
    CDBError("dataSourceToTile->getNumTimeSteps() should be 0");
    return 1;
  }

  dataSourceToTile->addStep(fileToTile);
  dataSourceToTile->setTimeStep(0);

  CDBDebug("Opening input file for tiles: %s", dataSourceToTile->getFileName().c_str());
  int status = reader.open(dataSourceToTile, CNETCDFREADER_MODE_OPEN_HEADER);
  if (status != 0) {
    CDBError("Unable to open input file for tiles: %s", dataSourceToTile->getFileName().c_str());
    return 1;
  }
  // Enable cache for the variable to tile, to speed up reading data for each tile. Not with optimizeextent: each tile reads its own part.
  dataSourceToTile->getFirstAvailableDataObject()->cdfVariable->enableCache = tileSettings.attr.optimizeextent != "true";
  // Extract time and set it.
  try {
    auto var = dataSourceToTile->getFirstAvailableDataObject()->cdfObject->getVariableNE("time");
    if (var == nullptr) {
      CDBError("No time variable found in the data source");
      throw(CDF_E_VARNOTFOUND);
    }
    var->readData(false);
    double timeValue = var->getDataAt<double>(0);
    auto adagucTime = CTime::GetCTimeInstance(var);
    auto timeString = adagucTime->dateToISOString(adagucTime->getDate(timeValue));
    dataSourceToTile->requiredDims.push_back(makeTimeBasedOGCDim("time", timeString));
    dataSourceToTile->getCDFDims()->push_back({.name = "time", .value = timeString.c_str(), .index = 0});
  } catch (int e) {
    CDBDebug("No time dimension found, creating a fake one with value 0 code [%s]", CDF::getErrorMessage(e).c_str());
    if (dataSourceToTile->requiredDims.size() == 0) {
      dataSourceToTile->requiredDims.push_back(makeEmptyOGCDim());
      dataSourceToTile->getCDFDims()->push_back({.name = "none", .value = "0", .index = 0});
    }
    // Source data has no time dimension.
  }

  // Make the tileset
  std::vector<DestinationGrids> tileSet = makeTileSet(*dataSourceToTile);

  // Write tiles
  std::string basename = CT::basename(fileToTile);
  basename = CT::substring(basename, 0, CT::lastIndexOf(basename, "."));
  std::string tileBasePath = CT::substring(fileToTile, 0, CT::lastIndexOf(fileToTile, "/"));
  if (tileSettings.attr.tilepath.empty() == false) {
    tileBasePath = tileSettings.attr.tilepath;
    tileBasePath = makeCleanPath(tileBasePath.c_str());
    if (!CDirReader::isDir(tileBasePath.c_str())) {

      CDirReader::makePublicDirectory(tileBasePath.c_str());
    }
  }

  srvParam->responceCrs = baseDataSource->nativeProj4;
  srvParam->geoParams.crs = srvParam->responceCrs;
  srvParam->WCS_GoNative = false;
  srvParam->geoParams.width = atoi(tileSettings.attr.tilewidthpx.c_str());
  srvParam->geoParams.height = atoi(tileSettings.attr.tileheightpx.c_str());
  // The tile size is given, so the writer must not calculate its own
  srvParam->dFound_WidthOrHeight = true;

  int index = 0;
  std::string suffix = CT::printf("_tmp%d", getpid());
  for (auto destGrid: tileSet) {
    CDataSource tmpDataSource = *dataSourceToTile;
    // The copy must not free the statistics of the original
    tmpDataSource.statistics = nullptr;
    index++;
    std::string destFileName = CT::printf("%s/%s-%.3d_%.3d_%.3dtile.nc", tileBasePath.c_str(), basename.c_str(), destGrid.level, destGrid.y, destGrid.x);
    std::string tmpFile = destFileName;
    tmpFile += suffix;
    // Only write if the file is not there already
    if (CDirReader::isFile(destFileName.c_str())) {
      continue;
    }
    CDBDebug("Generating  %s %0.1f done", CT::basename(destFileName).c_str(), (index / double(tileSet.size())) * 100.);
    srvParam->geoParams.bbox = destGrid.bbox;
    CNetCDFDataWriter wcsWriter;
    wcsWriter.silent = true;
    wcsWriter.init(srvParam, &tmpDataSource, tmpDataSource.getNumTimeSteps());
    std::vector<CDataSource *> dataSourcesToTile = {&tmpDataSource};
    wcsWriter.addData(dataSourcesToTile);
    wcsWriter.writeFile(tmpFile.c_str(), destGrid.level, true);

    rename(tmpFile.c_str(), destFileName.c_str());
    // Clean objectstore, just to be sure that scanning the files reads it fresh from disk
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(destFileName.c_str());
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(tmpFile.c_str());
    // Scan the file, add it to the db
    CDBFileScanner::scanFile(destFileName, &tmpDataSource, CDBFILESCANNER_DONTREMOVEDATAFROMDB | CDBFILESCANNER_UPDATEDB | CDBFILESCANNER_IGNOREFILTER | CDBFILESCANNER_DONOTTILE);
    // Close the created tile cdfObject
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(destFileName.c_str());
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(tmpFile.c_str());
  }
  // Close the source data
  reader.close();
  delete dataSourceToTile;

  // Should we really close the source data? For now we do.
  CDFObjectStore::getCDFObjectStore()->deleteCDFObject(fileToTile.c_str());

  varCacheClear();

  return 0;
};
