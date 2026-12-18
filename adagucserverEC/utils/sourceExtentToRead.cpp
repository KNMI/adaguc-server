#include <cmath>
#include "sourceExtentToRead.h"
#include "CCDFVariable.h"
#include "CCDFObject.h"
#include "CCDFNetCDFIO.h"
#include "GenericDataWarper/gdwFindPixelExtent.h"
#include "utils/projectionUtils.h"

// The part of the source grid that the destination grid needs: left is its first column and bottom its first row, right is the column
// after its last one and top the row after its last one.
// Reading only that part makes a request for a small area much faster, like the one cell of a sounding: without it the whole grid is
// read for every time step and level. Returns false when the whole grid is needed, or when the part cannot be told.
// Call after the header of the data source is opened, so that it has the size and bbox of the whole grid.
bool findSourceExtentToRead(CDataSource *dataSource, GeoParameters &destGeoParams, CImageWarper *warper, bool worldRepeats, int extraCells, i4box &extent) {
  // The source grid is also drawn in the parts of the destination grid beyond the edge of the world, see getWorldShifts in
  // CGenericDataWarper.h: another part of it
  if (worldRepeats) return false;
  // Data that a converter turns into a grid, or that is read with a stride, is read as a whole
  if (dataSource->formatConverterActive || dataSource->stride2DMap != 1) return false;
  // A grid in longitude and latitude that reaches beyond 180 degrees, like one from 0 to 360, is read as a whole and then put in
  // the order of -180 to 180 (useLonTransformation). A part of it would be columns of the file in the other order.
  if (dataSource->useLonTransformation != -1) return false;
  // A variable with its cache enabled, as tile creation does, is read once as a whole and used for every tile: it is not read again
  // for a part, so its data would not be that of the extent
  for (size_t j = 0; j < dataSource->getNumDataObjects(); j++) {
    CDF::Variable *variable = dataSource->getDataObject(j)->cdfVariable;
    if (variable == nullptr || variable->enableCache) return false;
  }
  // The x and y coordinates of the part are read from the file again, and those of the whole grid after that. That is possible for
  // a NetCDF file; for other formats, like KNMI HDF5, the reader makes the coordinates once, when it opens the file.
  if (dataSource->varX == nullptr || dataSource->varY == nullptr || dataSource->getNumDataObjects() == 0) return false;
  CDFObject *cdfObject = dataSource->getDataObject(0)->cdfObject;
  if (cdfObject == nullptr || dynamic_cast<CDFNetCDFReader *>((CDFReader *)cdfObject->getCDFReader()) == nullptr) return false;
  if (dataSource->varX->getParentCDFObject() != cdfObject || dataSource->varY->getParentCDFObject() != cdfObject) return false;

  GeoParameters sourceGeo;
  sourceGeo.width = dataSource->dWidth;
  sourceGeo.height = dataSource->dHeight;
  sourceGeo.bbox = dataSource->dfBBOX;
  sourceGeo.cellsizeX = dataSource->dfCellSizeX;
  sourceGeo.cellsizeY = dataSource->dfCellSizeY;
  sourceGeo.crs = dataSource->nativeProj4;
  int pixelExtent[4];
  gdwFindPixelExtent(pixelExtent, sourceGeo, destGeoParams, warper);
  extent = pixelExtent;
  // All -1 when no position of the destination grid has a place in the source grid; empty when the destination grid lies next to it
  if (extent.left < 0 || extent.bottom < 0 || extent.right <= extent.left || extent.top <= extent.bottom) return false;
  // More cells around the part, for what is drawn from the cells around a cell
  if (extraCells > 0) {
    extent = i4box{.left = extent.left - extraCells, .bottom = extent.bottom - extraCells, .right = extent.right + extraCells, .top = extent.top + extraCells};
    extent.clip({.left = 0, .bottom = 0, .right = dataSource->dWidth, .top = dataSource->dHeight});
  }
  // A grid around the whole world has its last column next to its first one, and what is drawn between those two needs both. A part
  // that reaches one of them, without being the whole width, would miss the other: then the whole width is read.
  bool reachesFirstOrLastColumn = extent.left <= 0 || extent.right >= dataSource->dWidth;
  if (reachesFirstOrLastColumn) {
    bool canGoAroundTheWorld = isMercatorProjection(sourceGeo.crs) || (isLonLatProjection(sourceGeo.crs) && std::fabs(sourceGeo.bbox.right - sourceGeo.bbox.left) > 359.0);
    if (canGoAroundTheWorld) {
      extent.left = 0;
      extent.right = dataSource->dWidth;
    }
  }
  i4point span = extent.span();
  long cells = long(span.x) * long(span.y);
  return cells < long(dataSource->dWidth) * long(dataSource->dHeight);
}

