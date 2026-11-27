// Tests of gdwFindPixelExtent, which finds the part of a source grid that a destination grid needs, so that only that part is read.
// The extent that it gives must hold every source cell that the destination grid uses, and should not be much larger.
//
// The source cells that are used are found here in another way: every pixel centre of the destination grid is projected to the
// source grid, one by one. gdwFindPixelExtent itself looks at a sample of positions only.
//
// These tests are part of testadagucserver. To run them do in the ./bin folder of adaguc-server:
// cmake --build . --target testadagucserver -j 10 -- && ctest --verbose -R testadagucserver

#include "CppUnitLite/TestHarness.h"
#include "CImageWarper.h"
#include "CServerConfig_CPPXSD.h"
#include "GenericDataWarper/gdwFindPixelExtent.h"
#include "Types/GeoParameters.h"
#include <cmath>
#include <string>
#include <vector>

// CHECK_EQUAL prints the values with StringFrom
static inline SimpleString StringFrom(const std::string &value) { return SimpleString(value.c_str()); }

namespace {
  const char *LONLAT = "+proj=longlat +ellps=WGS84 +datum=WGS84 +no_defs";
  const char *MERCATOR = "+proj=merc +a=6378137 +b=6378137 +lat_ts=0.0 +lon_0=0.0 +x_0=0.0 +y_0=0 +k=1.0 +units=m +nadgrids=@null +wktext +no_defs";
  const char *ROTATED_POLE = "+proj=ob_tran +o_proj=longlat +lon_0=5 +o_lat_p=38 +o_lon_p=0 +a=6378140 +b=6356750 +x_0=0 +y_0=0 +no_defs";
  const char *POLAR_STEREOGRAPHIC = "+proj=stere +lat_0=90 +lon_0=0 +lat_ts=60 +a=6378137 +b=6356752 +x_0=0 +y_0=0";
  const char *GEOSTATIONARY = "+proj=geos +lon_0=0 +h=35785831 +a=6378169 +b=6356583.8 +sweep=y +units=m +no_defs";

  // A grid: its projection, the outer edges of its cells and its number of cells. `top` is the edge of the first row, so a grid
  // that is stored from south to north has its top below its bottom; the same for a grid that is stored from east to west.
  struct TestGrid {
    std::string crs;
    double left, bottom, right, top;
    int width, height;
  };

  GeoParameters geoParameters(const TestGrid &grid) {
    GeoParameters geo;
    geo.width = grid.width;
    geo.height = grid.height;
    geo.bbox.left = grid.left;
    geo.bbox.bottom = grid.bottom;
    geo.bbox.right = grid.right;
    geo.bbox.top = grid.top;
    geo.cellsizeX = (grid.right - grid.left) / grid.width;
    geo.cellsizeY = (grid.bottom - grid.top) / grid.height;
    geo.crs = grid.crs;
    return geo;
  }

  struct ExtentResult {
    int extent[4] = {0, 0, 0, 0};
    // The source cells under the pixel centres of the destination grid
    bool usesCells = false;
    int firstColumn = 0, lastColumn = 0, firstRow = 0, lastRow = 0;
    int sourceWidth = 0, sourceHeight = 0;
    std::string error;
  };

  ExtentResult findExtent(const TestGrid &source, const TestGrid &destination) {
    ExtentResult result;
    result.sourceWidth = source.width;
    result.sourceHeight = source.height;
    std::vector<CServerConfig::XMLE_Projection> projections;
    GeoParameters sourceGeo = geoParameters(source), destinationGeo = geoParameters(destination);
    CImageWarper warper;
    if (warper.initreproj(source.crs.c_str(), destinationGeo, &projections) != 0) {
      result.error = "the projection could not be initialized";
      return result;
    }
    gdwFindPixelExtent(result.extent, sourceGeo, destinationGeo, &warper);

    for (int j = 0; j < destination.height; j++) {
      for (int i = 0; i < destination.width; i++) {
        double x = destination.left + (i + 0.5) / destination.width * (destination.right - destination.left);
        double y = destination.top + (j + 0.5) / destination.height * (destination.bottom - destination.top);
        if (warper.isProjectionRequired()) {
          if (proj_trans_generic(warper.projSourceToDest, PJ_INV, &x, sizeof(double), 1, &y, sizeof(double), 1, nullptr, 0, 0, nullptr, 0, 0) != 1) continue;
        }
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        double column = std::floor((x - source.left) / (source.right - source.left) * source.width);
        double row = std::floor((y - source.top) / (source.bottom - source.top) * source.height);
        if (column < 0 || column >= source.width || row < 0 || row >= source.height) continue;
        if (!result.usesCells) {
          result.firstColumn = result.lastColumn = (int)column;
          result.firstRow = result.lastRow = (int)row;
          result.usesCells = true;
        }
        result.firstColumn = std::min(result.firstColumn, (int)column);
        result.lastColumn = std::max(result.lastColumn, (int)column);
        result.firstRow = std::min(result.firstRow, (int)row);
        result.lastRow = std::max(result.lastRow, (int)row);
      }
    }
    warper.closereproj();
    return result;
  }

  std::string describe(const ExtentResult &result) {
    std::string used = result.usesCells ? "columns " + std::to_string(result.firstColumn) + ".." + std::to_string(result.lastColumn) + ", rows " + std::to_string(result.firstRow) + ".." +
                                              std::to_string(result.lastRow)
                                        : "no cells";
    return "extent [" + std::to_string(result.extent[0]) + "," + std::to_string(result.extent[1]) + "," + std::to_string(result.extent[2]) + "," + std::to_string(result.extent[3]) +
           "] of a grid of " + std::to_string(result.sourceWidth) + " x " + std::to_string(result.sourceHeight) + ", used: " + used;
  }

  // "" when the extent holds every source cell that the destination grid uses, and is a part of the source grid
  std::string holdsTheCellsThatAreUsed(const ExtentResult &result) {
    if (!result.error.empty()) return result.error;
    const int *extent = result.extent;
    bool nothing = extent[0] == -1 && extent[1] == -1 && extent[2] == -1 && extent[3] == -1;
    if (nothing) return result.usesCells ? "no extent, " + describe(result) : "";
    if (extent[0] < 0 || extent[1] < 0 || extent[2] > result.sourceWidth || extent[3] > result.sourceHeight || extent[0] > extent[2] || extent[1] > extent[3]) {
      return "not a part of the grid: " + describe(result);
    }
    if (!result.usesCells) return "";
    if (extent[0] > result.firstColumn || extent[2] <= result.lastColumn || extent[1] > result.firstRow || extent[3] <= result.lastRow) return "cells are missing: " + describe(result);
    return "";
  }

  // "" when the extent is also not much larger than the cells that are used: at most `cells` plus `fraction` of their number more, at each side
  std::string isTight(const ExtentResult &result, int cells, double fraction) {
    std::string problem = holdsTheCellsThatAreUsed(result);
    if (!problem.empty()) return problem;
    if (!result.usesCells) return "no cells are used, " + describe(result);
    int columns = result.lastColumn - result.firstColumn + 1, rows = result.lastRow - result.firstRow + 1;
    int marginX = cells + (int)std::ceil(columns * fraction), marginY = cells + (int)std::ceil(rows * fraction);
    if (result.extent[2] - result.extent[0] > columns + 2 * marginX || result.extent[3] - result.extent[1] > rows + 2 * marginY) return "larger than needed: " + describe(result);
    return "";
  }

  bool isTheWholeGrid(const ExtentResult &result) {
    return result.extent[0] == 0 && result.extent[1] == 0 && result.extent[2] == result.sourceWidth && result.extent[3] == result.sourceHeight;
  }

  bool isEmpty(const ExtentResult &result) { return result.extent[0] == result.extent[2] || result.extent[1] == result.extent[3]; }

  // Source grids
  const TestGrid WORLD = {LONLAT, -180, -90, 180, 90, 1440, 720};              // 0.25 degree, stored from north to south
  const TestGrid WORLD_SOUTH_FIRST = {LONLAT, -180, 90, 180, -90, 1440, 720};  // stored from south to north
  const TestGrid WORLD_EAST_FIRST = {LONLAT, 180, -90, -180, 90, 1440, 720};   // stored from east to west
  const TestGrid EUROPE = {LONLAT, -10, 35, 30, 70, 400, 350};                 // 0.1 degree
  const TestGrid ROTATED = {ROTATED_POLE, -10, -8, 10, 8, 1000, 800};          // 0.02 rotated degrees, around 5 east, 52 north
  const TestGrid RADAR = {POLAR_STEREOGRAPHIC, 0, -4415000, 700000, -3650000, 700, 765}; // 1 km, over the Netherlands
  const TestGrid ARCTIC = {POLAR_STEREOGRAPHIC, -4000000, -4000000, 4000000, 4000000, 800, 800}; // 10 km, around the north pole
  const TestGrid DISK = {GEOSTATIONARY, -5568000, -5568000, 5568000, 5568000, 3712, 3712}; // 3 km, the whole disk of a satellite
} // namespace

// The same projection: the extent is the cells under the bbox, whatever the order in which the grid is stored
TEST(gdwFindPixelExtent, sameProjection) {
  TestGrid netherlands = {LONLAT, 3, 50, 8, 54, 250, 200};
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD, netherlands), 3, 0));
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD_SOUTH_FIRST, netherlands), 3, 0));
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD_EAST_FIRST, netherlands), 3, 0));
  // Fewer pixels than cells: the cells under the whole bbox, which is half a pixel of 4 cells more than the pixel centres use
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD, {LONLAT, 3, 50, 8, 54, 5, 4}), 3 + 2, 0));
  // One pixel
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD, {LONLAT, 5.1, 52.0, 5.2, 52.1, 1, 1}), 3, 0));
  // A destination grid that is stored the other way around
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD, {LONLAT, 3, 54, 8, 50, 250, 200}), 3, 0));
}

// Another projection: the edges of the bbox are curves in the source grid
TEST(gdwFindPixelExtent, otherProjection) {
  TestGrid netherlands = {LONLAT, 3, 50.5, 7.5, 54, 300, 250};
  CHECK_EQUAL(std::string(""), isTight(findExtent(ROTATED, netherlands), 4, 0.05));
  CHECK_EQUAL(std::string(""), isTight(findExtent(RADAR, netherlands), 4, 0.05));
  CHECK_EQUAL(std::string(""), isTight(findExtent(DISK, {LONLAT, -20, 30, 20, 60, 400, 300}), 4, 0.05));
  // A map tile in mercator of a grid in longitude and latitude
  CHECK_EQUAL(std::string(""), isTight(findExtent(WORLD, {MERCATOR, 0, 6261721, 1252344, 7514065, 256, 256}), 4, 0.05));
  // One position, as a sounding has
  CHECK_EQUAL(std::string(""), isTight(findExtent(ROTATED, {LONLAT, 5.1795, 52.0995, 5.1805, 52.1005, 1, 1}), 4, 0));
  CHECK_EQUAL(std::string(""), isTight(findExtent(RADAR, {LONLAT, 5.1795, 52.0995, 5.1805, 52.1005, 1, 1}), 4, 0));
}

// The pole lies in the bbox: the edges of the bbox are not where the source grid is used the furthest
TEST(gdwFindPixelExtent, aroundThePole) {
  // All longitudes north of 70 degrees: a circle around the pole in the source grid, of 2200 km to every side
  ExtentResult result = findExtent(ARCTIC, {LONLAT, -180, 70, 180, 90, 720, 80});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(result));
  // A part of it: a wedge with the pole at its tip
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(ARCTIC, {LONLAT, -60, 70, 30, 90, 360, 80})));
}

// A destination grid that is larger than the source grid needs the whole source grid; one that lies next to it needs nothing
TEST(gdwFindPixelExtent, largerThanOrOutsideTheSourceGrid) {
  ExtentResult whole = findExtent(EUROPE, {LONLAT, -180, -90, 180, 90, 720, 360});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(whole));
  CHECK(isTheWholeGrid(whole));
  whole = findExtent(ROTATED, {LONLAT, -60, 20, 80, 80, 700, 300});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(whole));
  CHECK(isTheWholeGrid(whole));

  ExtentResult outside = findExtent(EUROPE, {LONLAT, 100, -10, 120, 10, 200, 200});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(outside));
  CHECK(isEmpty(outside));
  outside = findExtent(RADAR, {LONLAT, -80, 20, -60, 40, 200, 200});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(outside));
  CHECK(isEmpty(outside));
}

// Positions of the destination grid that have no place in the projection of the source grid, or one that is very far away

// The whole world for a satellite that sees one side of it: the disk is used up to its edge
TEST(gdwFindPixelExtent, wholeWorldForASatellite) { CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(DISK, {LONLAT, -180, -90, 180, 90, 720, 360}))); }

// A part of the world that has the edge of the disk in it
TEST(gdwFindPixelExtent, edgeOfTheDisk) { CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(DISK, {LONLAT, 40, 0, 120, 60, 400, 300}))); }

// The other side of the world: nothing of the disk
TEST(gdwFindPixelExtent, otherSideOfTheWorld) {
  ExtentResult result = findExtent(DISK, {LONLAT, 150, -30, 170, 30, 100, 300});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(result));
  CHECK(!result.usesCells);
}

// The whole world, with the south pole, for a grid around the north pole: the south pole is infinitely far away in its projection
TEST(gdwFindPixelExtent, southPoleForAGridAroundTheNorthPole) { CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(ARCTIC, {LONLAT, -180, -90, 180, 90, 720, 360}))); }

TEST(gdwFindPixelExtent, southPoleForASmallGrid) { CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(RADAR, {LONLAT, -180, -90, 180, 90, 720, 360}))); }

// Far to the south for a grid around the north pole: the positions are very far away in its projection, but they have a place
// there. Nothing of the grid is needed, and nothing is read.
TEST(gdwFindPixelExtent, veryFarAway) {
  ExtentResult result = findExtent(ARCTIC, {LONLAT, 0, -89, 90, -80, 90, 100});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(result));
  CHECK(!result.usesCells);
  CHECK(isEmpty(result));
}

// With the south pole itself, which has no place in that projection: the whole grid, to be sure
TEST(gdwFindPixelExtent, withAPositionWithoutAPlace) {
  ExtentResult result = findExtent(ARCTIC, {LONLAT, 0, -90, 90, -80, 90, 100});
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(result));
  CHECK(isTheWholeGrid(result) || isEmpty(result));
}

// The date line: both ends of a grid of the world are used. Mercator from 170 degrees east to 170 degrees west, as a map that is
// panned across the date line asks for.
TEST(gdwFindPixelExtent, mercatorAcrossTheDateLine) {
  CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(WORLD, {MERCATOR, 18924313, 4000000, 21150702, 6000000, 400, 360})));
}

// Longitudes above 180 degrees for a grid around the north pole: 170 east to 170 west there too
TEST(gdwFindPixelExtent, longitudesAbove180) { CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(findExtent(ARCTIC, {LONLAT, 170, 60, 190, 80, 200, 200}))); }

// A source grid in longitude and latitude from 0 to 360 degrees: a longitude of the western hemisphere is found below 0, while
// it is in the second half of the grid. The whole width is taken, for every part of the world.
TEST(gdwFindPixelExtent, sourceGridFrom0To360) {
  const TestGrid world360 = {LONLAT, 0, -90, 360, 90, 1440, 720};
  for (const TestGrid &destination : {TestGrid{LONLAT, -100, 30, -90, 40, 100, 100}, TestGrid{LONLAT, 3, 50, 8, 54, 100, 100}, TestGrid{MERCATOR, -11131949, 3503549, -10018754, 4865942, 256, 256}}) {
    ExtentResult result = findExtent(world360, destination);
    CHECK_EQUAL(std::string(""), holdsTheCellsThatAreUsed(result));
    LONGS_EQUAL(0, result.extent[0]);
    LONGS_EQUAL(world360.width, result.extent[2]);
    // The rows are those of the bbox
    CHECK(result.extent[3] - result.extent[1] < world360.height / 4);
  }
}

// Many parts of the world, of every size, for each kind of source grid: the extent always holds the cells that are used
TEST(gdwFindPixelExtent, randomParts) {
  unsigned int seed = 12345;
  auto random = [&seed](double from, double to) {
    seed = seed * 1664525u + 1013904223u;
    return from + (to - from) * ((seed >> 8) & 0xFFFFFF) / double(0x1000000);
  };
  const TestGrid sources[] = {WORLD, WORLD_SOUTH_FIRST, EUROPE, ROTATED, RADAR, ARCTIC, DISK};
  int extentsWithCells = 0, smallerThanTheGrid = 0;
  for (const TestGrid &source : sources) {
    for (int number = 0; number < 60; number++) {
      // In longitude and latitude, from a tenth of a degree to a third of the world, also across the date line and up to the poles
      double width = std::pow(10, random(-1, 2.08)), height = std::min(width * random(0.3, 1.5), 170.0);
      double left = random(-180, 200 - width), bottom = random(-90, 90 - height);
      TestGrid destination = {LONLAT, left, bottom, left + width, bottom + height, (int)random(1, 60), (int)random(1, 45)};
      if (number % 3 == 0) {
        // A square in mercator, as a map tile is
        double size = std::pow(10, random(4, 7)), x = random(-20000000, 20000000 - size), y = random(-12000000, 12000000 - size);
        destination = {MERCATOR, x, y, x + size, y + size, (int)random(1, 60), (int)random(1, 45)};
      }
      ExtentResult result = findExtent(source, destination);
      std::string problem = holdsTheCellsThatAreUsed(result);
      if (!problem.empty()) {
        problem += " for the bbox " + std::to_string(destination.left) + "," + std::to_string(destination.bottom) + "," + std::to_string(destination.right) + "," +
                   std::to_string(destination.top) + " of " + std::to_string(destination.width) + " x " + std::to_string(destination.height) + " pixels in " + destination.crs +
                   ", source " + source.crs;
      }
      CHECK_EQUAL(std::string(""), problem);
      if (result.usesCells) {
        extentsWithCells++;
        if (!isTheWholeGrid(result)) smallerThanTheGrid++;
      }
    }
  }
  // The test is of use only when parts of the grids are found: most of the bboxes that use cells need a part of the grid only
  CHECK(extentsWithCells > 100);
  CHECK(smallerThanTheGrid > extentsWithCells / 2);
}
