#include <algorithm>
#include <cmath>
#include "sourceExtentToRead.h"
#include "CCDFVariable.h"
#include "CCDFObject.h"
#include "CCDFNetCDFIO.h"
#include "GenericDataWarper/gdwFindPixelExtent.h"
#include "utils/projectionUtils.h"

// A destination grid in longitude and latitude can reach beyond 180 degrees east or west, like a bbox from 0 to 360 or from 170 to
// 190: there the world repeats. The same goes for a grid in Mercator that reaches beyond the edge of its world, 20037508 m for
// EPSG:3857. The source grid, which lies in the first world, is found in such a part when the destination grid is shifted by a whole
// number of times the width of the world. Returns the shifts of the bbox for which it then lies, at least partly, in the first
// world; none for a bbox within the first world, and none for another projection.
std::vector<double> getWorldShifts(const std::string &destinationProj4, const f8box &bbox, CImageWarper &warper) {
  std::vector<double> shifts;
  const double left = std::min(bbox.left, bbox.right), right = std::max(bbox.left, bbox.right);
  const int maxTimes = 2; // A bbox of up to two worlds further
  // How many times the width of the world the first and the last x of the bbox must be shifted to lie in the first world
  int timesAtLeft = 0, timesAtRight = 0;
  double world = 0;
  // A bbox that ends at the edge of the world can be a fraction beyond it, by the rounding of a calculation: that is not another world
  const double rounding = 1e-9;

  if (isLonLatProjection(destinationProj4)) {
    world = 360;
    auto timesToFirstWorld = [world](double x) { return -std::floor((x + world / 2) / world); };
    double atLeft = timesToFirstWorld(left + rounding * world), atRight = timesToFirstWorld(right - rounding * world);
    if (std::fabs(atLeft) > maxTimes || std::fabs(atRight) > maxTimes) return shifts;
    timesAtLeft = int(atLeft);
    timesAtRight = int(atRight);
  } else if (isMercatorProjection(destinationProj4)) {
    // The width of the world, from the size of a degree of longitude. One of the two degrees can lie across the edge of the world,
    // for a projection with another central meridian: that one is not the largest.
    auto xOfLongitude = [&warper](double longitude, double &x) {
      double y = 0;
      x = longitude;
      return warper.reprojfromLatLon(x, y) == 0;
    };
    double x0, x1, x10, x11;
    if (!xOfLongitude(0, x0) || !xOfLongitude(1, x1) || !xOfLongitude(10, x10) || !xOfLongitude(11, x11)) return shifts;
    world = 360 * std::max(x1 - x0, x11 - x10);
    if (!(world > 0) || !std::isfinite(world)) return shifts;
    // An x in another world has the longitude of the same place in the first world, and that longitude has the x of the first world
    const double middleY = (bbox.bottom + bbox.top) / 2;
    auto timesToFirstWorld = [&warper, world, middleY, maxTimes](double x, int &times) {
      double longitude = x, latitude = middleY;
      if (warper.reprojToLatLon(longitude, latitude) != 0 || !std::isfinite(longitude) || !std::isfinite(latitude)) return false;
      longitude -= 360 * std::floor((longitude + 180) / 360);
      double xInFirstWorld = longitude, y = std::min(std::max(latitude, -89.0), 89.0);
      if (warper.reprojfromLatLon(xInFirstWorld, y) != 0) return false;
      double timesWithFraction = (xInFirstWorld - x) / world;
      if (std::fabs(timesWithFraction) > maxTimes + 0.5 || std::fabs(timesWithFraction - std::round(timesWithFraction)) > 1e-6) return false;
      times = int(std::lround(timesWithFraction));
      return true;
    };
    if (!timesToFirstWorld(left + rounding * world, timesAtLeft) || !timesToFirstWorld(right - rounding * world, timesAtRight)) return shifts;
  } else {
    return shifts;
  }

  // The left side of the bbox lies in the same world as the right side or in one further west, which needs a larger shift to the east
  for (int times = timesAtRight; times <= timesAtLeft; times++) {
    if (times != 0) shifts.push_back(times * world);
  }
  return shifts;
}

// The part of the source grid that the destination grid needs: [first column, first row, column after the last, row after the last].
// Reading only that part makes a request for a small area much faster, like the one cell of a sounding: without it the whole grid is
// read for every time step and level. Returns false when the whole grid is needed, or when the part cannot be told.
// Call after the header of the data source is opened, so that it has the size and bbox of the whole grid.
bool findSourceExtentToRead(CDataSource *dataSource, GeoParameters &destGeoParams, CImageWarper *warper, bool worldRepeats, int extraCells, int *extent) {
  // The source grid is also drawn in the parts of the destination grid beyond the edge of the world, see getWorldShifts: another part of it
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
  gdwFindPixelExtent(extent, sourceGeo, destGeoParams, warper);
  // All -1 when no position of the destination grid has a place in the source grid; empty when the destination grid lies next to it
  if (extent[0] < 0 || extent[1] < 0 || extent[2] <= extent[0] || extent[3] <= extent[1]) return false;
  // More cells around the part, for what is drawn from the cells around a cell
  if (extraCells > 0) {
    extent[0] = std::max(0, extent[0] - extraCells);
    extent[1] = std::max(0, extent[1] - extraCells);
    extent[2] = std::min(dataSource->dWidth, extent[2] + extraCells);
    extent[3] = std::min(dataSource->dHeight, extent[3] + extraCells);
  }
  // A grid around the whole world has its last column next to its first one, and what is drawn between those two needs both. A part
  // that reaches one of them, without being the whole width, would miss the other: then the whole width is read.
  bool reachesFirstOrLastColumn = extent[0] <= 0 || extent[2] >= dataSource->dWidth;
  if (reachesFirstOrLastColumn) {
    bool canGoAroundTheWorld = isMercatorProjection(sourceGeo.crs) || (isLonLatProjection(sourceGeo.crs) && std::fabs(sourceGeo.bbox.right - sourceGeo.bbox.left) > 359.0);
    if (canGoAroundTheWorld) {
      extent[0] = 0;
      extent[2] = dataSource->dWidth;
    }
  }
  long cells = long(extent[2] - extent[0]) * long(extent[3] - extent[1]);
  return cells < long(dataSource->dWidth) * long(dataSource->dHeight);
}

