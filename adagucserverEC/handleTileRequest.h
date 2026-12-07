#ifndef HANDLETILEREQUEST_H
#define HANDLETILEREQUEST_H

#include <map>
#include <optional>
#include "CDBStore.h"
#include "CServerParams.h"
#include "CDataSource.h"
#include "CImageWarper.h"
#include "Types/LayerMetadataType.h"

/**
 * Finds the tiles for a request on a layer with TileSettings: the files of one tiling level within the requested bounding box.
 * - A request for one location (GetPointValue, EDR position) reads the finest tile at that location.
 * - WCS GetCoverage (EDR cube) reads the coarsest level which still has the requested resolution.
 * - Other requests, like GetMap, read the level where the number of tiles matches the size of the image.
 * @return The store with the files and dimension indices for CRequest, or nullptr when there are no tiles.
 */
CDBStore::Store *handleTileRequest(CDataSource *dataSource);

/** The grid of the source data of a layer, as stored in the layer metadata in the database. */
LayerMetadata getLayerMetadataFromDb(CDataSource *dataSource);

/** The extent of inputbox in the destination projection of the warper. Empty when no point of the box can be projected. */
std::optional<f8box> reprojectExtent(CImageWarper &warper, f8box inputbox);

/**
 * The size of the cells of a requested grid, in cells of the source grid.
 * @param warper projects from the projection of the requested grid to the projection of the source grid
 * @param inputbox the bounding box of the requested grid
 * @param cellSizeX, cellSizeY the size of the cells of the requested grid
 * @param sourceCellSizeX, sourceCellSizeY the size of the cells of the source grid
 * @return The median over the requested grid of the size in the direction with the most detail. 0 when it cannot be determined.
 */
double findCellSizeInSourceCells(CImageWarper &warper, f8box inputbox, double cellSizeX, double cellSizeY, double sourceCellSizeX, double sourceCellSizeY);

/** The coarsest tiling level which has cells that are not larger than the given size in cells of the source grid. Level 1 has the cells of the source grid. */
int findTilingLevelForCellSize(double cellSizeInSourceCells);

/** The tiling level of which the number of tiles is closest to targetNrOfTiles. numTilesPerLevel must not be empty. */
int findTilingLevelForNumberOfTiles(const std::map<int, int> &numTilesPerLevel, int targetNrOfTiles);

/**
 * The coarsest available tiling level which is not coarser than wantedLevel, or the finest level there is. When that level has more
 * than maxTilesInImage tiles, the first coarser level which fits is taken. numTilesPerLevel must not be empty.
 */
int findTilingLevelForResolution(const std::map<int, int> &numTilesPerLevel, int wantedLevel, size_t maxTilesInImage);

#endif
