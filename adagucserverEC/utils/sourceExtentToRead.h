#ifndef SOURCEEXTENTTOREAD_H
#define SOURCEEXTENTTOREAD_H

#include "CDataSource.h"
#include "CImageWarper.h"
#include "Types/GeoParameters.h"

/*
 * Reading only the part of a source grid that a request needs, instead of the whole grid. Used for WCS GetCoverage as NetCDF (and so
 * the EDR cube), for tile creation and for WMS GetMap.
 */

// The part of the source grid that the destination grid needs: [first column, first row, column after the last, row after the last].
// Returns false when the whole grid is needed, or when the part cannot be told. Call after the header of the data source is opened,
// so that it has the size and bbox of the whole grid.
// - worldRepeats: the destination grid reaches beyond the edge of the world, see getWorldShifts in CGenericDataWarper.h: the whole
//   grid is needed.
// - extraCells: cells to add at each side, for what is drawn from the cells around a cell, like a smoothing filter.
bool findSourceExtentToRead(CDataSource *dataSource, GeoParameters &destGeoParams, CImageWarper *warper, bool worldRepeats, int extraCells, int *extent);

#endif
