#ifndef SOURCEEXTENTTOREAD_H
#define SOURCEEXTENTTOREAD_H

#include <string>
#include <vector>
#include "CDataSource.h"
#include "CImageWarper.h"
#include "Types/GeoParameters.h"

/*
 * Reading only the part of a source grid that a request needs, instead of the whole grid. Used for WCS GetCoverage as NetCDF (and so
 * the EDR cube), for tile creation and for WMS GetMap.
 */

// After a part of the source grid is read, the x and y coordinates that are loaded are those of that part, and a variable is not read
// again while it has data. This frees them when it goes out of scope: the next time step or tile, or another layer of the same file,
// needs the coordinates of the whole grid to find its own part.
struct AxesOfExtent {
  CDataSource *dataSource = nullptr; // Set when a part of the grid of this data source is read
  ~AxesOfExtent() {
    if (dataSource != nullptr && dataSource->varX != nullptr && dataSource->varY != nullptr) {
      dataSource->varX->freeData();
      dataSource->varY->freeData();
    }
  }
};

// Where the world repeats in a destination grid: the shifts of its bbox for which it lies, at least partly, in the first world. A
// destination grid in longitude and latitude can reach beyond 180 degrees east or west, like a bbox from 0 to 360 or from 170 to 190,
// and a grid in Mercator beyond the edge of its world, 20037508 m for EPSG:3857. None for a bbox within the first world, and none for
// another projection. The warper is that of the source grid to this destination grid.
std::vector<double> getWorldShifts(const std::string &destinationProj4, const f8box &bbox, CImageWarper &warper);

// The part of the source grid that the destination grid needs: [first column, first row, column after the last, row after the last].
// Returns false when the whole grid is needed, or when the part cannot be told. Call after the header of the data source is opened,
// so that it has the size and bbox of the whole grid.
// - worldRepeats: the destination grid reaches beyond the edge of the world, see getWorldShifts: the whole grid is needed.
// - extraCells: cells to add at each side, for what is drawn from the cells around a cell, like a smoothing filter.
bool findSourceExtentToRead(CDataSource *dataSource, GeoParameters &destGeoParams, CImageWarper *warper, bool worldRepeats, int extraCells, int *extent);

#endif
