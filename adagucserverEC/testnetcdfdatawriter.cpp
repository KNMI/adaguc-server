// Tests of the destination grid and the sampling of CNetCDFDataWriter, which writes WCS GetCoverage as NetCDF and so the EDR cube.
// They are the examples of doc/tutorials/Configure_EDR_service.md, on the grid of its figures: a rotated pole grid of 20 x 14 cells of
// 0.1 rotated degrees, in which every cell holds row * 100 + column. So a value in the output tells which source cell it came from.
// The same examples are tested through EDR in python/python_fastapi_server/test_ogc_api_edr_cube_resolution.py.
//
// These tests are part of testadagucserver. To run them do in the ./bin folder of adaguc-server:
// cmake --build . --target testadagucserver -j 10 -- && ctest --verbose -R testadagucserver

#include "CppUnitLite/TestHarness.h"
#include "CCDFNetCDFIO.h"
#include "CCDFObject.h"
#include "CDFObjectStore.h"
#include "CDataReader.h"
#include "CDataSource.h"
#include "CNetCDFDataWriter.h"
#include "COGCDims.h"
#include "CServerConfig_CPPXSD.h"
#include "CServerParams.h"
#include "CXMLSerializerInterface.h"
#include <cmath>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

// CHECK_EQUAL prints the values with StringFrom
static inline SimpleString StringFrom(const std::string &value) { return SimpleString(value.c_str()); }

namespace {
  const int COLUMNS = 20, ROWS = 14;
  const double CELLSIZE = 0.1, LEFT = -1.0, BOTTOM = -0.7; // Outer edges of the grid, in rotated degrees
  const double POLE_LATITUDE = 38, POLE_LONGITUDE = -175;  // The centre of the grid is at 5 degrees east, 52 degrees north
  const char *NATIVE = "native";
  const char *TIME_UNITS = "hours since 2026-01-01 00:00:00", *TIME_VALUE = "2026-01-01T00:00:00Z";

  // A directory for the files of these tests, removed when the test program ends
  std::string testDirectory() {
    struct Directory {
      std::filesystem::path path = std::filesystem::temp_directory_path() / ("testnetcdfdatawriter_" + std::to_string(getpid()));
      Directory() { std::filesystem::create_directories(path); }
      ~Directory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
      }
    };
    static Directory directory;
    return directory.path.string();
  }

  // Writes the source grid once, and returns its file name
  std::string sourceGridFile() {
    static std::string fileName;
    if (!fileName.empty()) return fileName;
    fileName = testDirectory() + "/rotated_pole_cells.nc";

    CDFObject cdfObject;
    auto addAxis = [&cdfObject](const char *name, int size, double start) {
      CDF::Dimension *dimension = new CDF::Dimension(name, size);
      cdfObject.addDimension(dimension);
      CDF::Variable *variable = new CDF::Variable(name, CDF_DOUBLE, {dimension}, true);
      cdfObject.addVariable(variable);
      variable->setAttributeText("standard_name", (std::string("projection_") + name + "_coordinate").c_str());
      variable->allocateData(size);
      // Cell centres
      for (int j = 0; j < size; j++) ((double *)variable->data)[j] = start + (j + 0.5) * CELLSIZE;
      return dimension;
    };
    CDF::Dimension *dimensionX = addAxis("x", COLUMNS, LEFT);
    CDF::Dimension *dimensionY = addAxis("y", ROWS, BOTTOM);

    // One time step. With a configured time dimension the layer needs no database to find its dimensions.
    CDF::Dimension *dimensionTime = new CDF::Dimension("time", 1);
    cdfObject.addDimension(dimensionTime);
    CDF::Variable *time = new CDF::Variable("time", CDF_DOUBLE, {dimensionTime}, true);
    cdfObject.addVariable(time);
    time->setAttributeText("standard_name", "time");
    time->setAttributeText("units", TIME_UNITS);
    time->allocateData(1);
    ((double *)time->data)[0] = 0;

    CDF::Variable *crs = new CDF::Variable("crs", CDF_CHAR, {}, false);
    cdfObject.addVariable(crs);
    crs->setAttributeText("grid_mapping_name", "rotated_latitude_longitude");
    crs->setAttribute("grid_north_pole_latitude", CDF_DOUBLE, POLE_LATITUDE);
    crs->setAttribute("grid_north_pole_longitude", CDF_DOUBLE, POLE_LONGITUDE);
    crs->allocateData(1);
    ((char *)crs->data)[0] = 0;

    CDF::Variable *cell = new CDF::Variable("cell", CDF_FLOAT, {dimensionTime, dimensionY, dimensionX}, false);
    cdfObject.addVariable(cell);
    cell->setAttributeText("grid_mapping", "crs");
    cell->setAttributeText("units", "1");
    cell->allocateData(COLUMNS * ROWS);
    for (int row = 0; row < ROWS; row++) {
      for (int column = 0; column < COLUMNS; column++) ((float *)cell->data)[row * COLUMNS + column] = row * 100 + column;
    }

    CDFNetCDFWriter writer(&cdfObject);
    writer.setNetCDFMode(4);
    if (writer.write(fileName.c_str()) != 0) fileName = "";
    return fileName;
  }

  // The parameters of a WCS GetCoverage request that set the destination grid
  struct CoverageRequest {
    std::string crs; // "EPSG:4326", or NATIVE for the projection of the source grid
    double left, bottom, right, top;
    int width = 0, height = 0; // WIDTH and HEIGHT, 0 when not given
    double resX = 0, resY = 0; // RESX and RESY, 0 when not given
  };

  // The grid that CNetCDFDataWriter wrote
  struct Coverage {
    bool ok = false;
    std::vector<double> x, y;  // Cell centres, y in the order of the file
    std::vector<float> values; // Rows of y by columns of x
    float at(size_t row, size_t column) const { return values[row * x.size() + column]; }
  };

  Coverage getCoverage(const CoverageRequest &request) {
    Coverage coverage;
    std::string sourceFile = sourceGridFile();
    if (sourceFile.empty()) return coverage;
    std::string directory = testDirectory();

    CServerConfig config;
    std::string configuration = "<Configuration><TempDir value=\"" + directory +
                                "\"/>"
                                "<Projection id=\"EPSG:4326\" proj4=\"+proj=longlat +ellps=WGS84 +datum=WGS84 +no_defs\"/>"
                                "<Projection id=\"EPSG:3857\" proj4=\"+proj=merc +a=6378137 +b=6378137 +lat_ts=0.0 +lon_0=0.0 +x_0=0.0 +y_0=0 +k=1.0 +units=m "
                                "+nadgrids=@null +wktext +no_defs\"/>"
                                "<Legend name=\"gray\" type=\"colorRange\"><palette index=\"0\" red=\"0\" green=\"0\" blue=\"0\"/>"
                                "<palette index=\"240\" red=\"255\" green=\"255\" blue=\"255\"/></Legend>"
                                "<Style name=\"cells\"><Legend>gray</Legend></Style>"
                                "<Layer type=\"database\"><Name>cell</Name><Styles>cells</Styles><FilePath>" +
                                sourceFile + "</FilePath><Variable>cell</Variable><Dimension name=\"time\" units=\"ISO8601\">time</Dimension></Layer></Configuration>";
    if (parseConfig(&config, configuration, "test") != 0) return coverage;
    CServerParams srvParam;
    srvParam.cfg = &config.Configuration[0];

    // The data source of the layer, with its one file and its one time step
    CDataSource dataSource;
    dataSource.setCFGLayer(&srvParam, &srvParam.cfg->Layer[0], 0);
    dataSource.addStep(sourceFile);
    dataSource.setTimeStep(0);
    dataSource.requiredDims.push_back(makeTimeBasedOGCDim("time", TIME_VALUE));
    dataSource.getCDFDims()->push_back({.name = "time", .value = TIME_VALUE, .index = 0});
    {
      CDataReader reader;
      reader.silent = true;
      if (reader.open(&dataSource, CNETCDFREADER_MODE_OPEN_HEADER) != 0) return coverage;
    }

    // What CRequest sets for a WCS GetCoverage with a CRS and a BBOX
    srvParam.WCS_GoNative = 0;
    srvParam.geoParams.crs = request.crs == NATIVE ? dataSource.nativeProj4 : request.crs;
    srvParam.responceCrs = srvParam.geoParams.crs;
    double bbox[] = {request.left, request.bottom, request.right, request.top};
    srvParam.geoParams.bbox = bbox;
    srvParam.dFound_BBOX = 1;
    if (request.width != 0) {
      srvParam.geoParams.width = request.width;
      srvParam.geoParams.height = request.height;
      srvParam.dFound_WidthOrHeight = true;
    }
    srvParam.dfResX = request.resX;
    srvParam.dfResY = request.resY;

    std::string outputFile = directory + "/coverage.nc";
    {
      CNetCDFDataWriter writer;
      writer.silent = true;
      std::vector<CDataSource *> dataSources = {&dataSource};
      if (writer.init(&srvParam, &dataSource, 1) != 0 || writer.addData(dataSources) != 0 || writer.writeFile(outputFile.c_str(), -1, false) != 0) return coverage;
    }
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(sourceFile.c_str());

    CDFNetCDFReader reader;
    CDFObject cdfObject;
    cdfObject.attachCDFReader(&reader);
    if (reader.open(outputFile.c_str()) != 0) return coverage;
    CDF::Variable *x = cdfObject.getVariableNE("x"), *y = cdfObject.getVariableNE("y"), *cell = cdfObject.getVariableNE("cell");
    if (x == nullptr || y == nullptr || cell == nullptr) return coverage;
    if (x->readData(CDF_DOUBLE) != 0 || y->readData(CDF_DOUBLE) != 0 || cell->readData(CDF_FLOAT) != 0) return coverage;
    coverage.x.assign((double *)x->data, (double *)x->data + x->getSize());
    coverage.y.assign((double *)y->data, (double *)y->data + y->getSize());
    coverage.values.assign((float *)cell->data, (float *)cell->data + cell->getSize());
    coverage.ok = coverage.values.size() == coverage.x.size() * coverage.y.size();
    return coverage;
  }

  // The values of one axis, which are the centres of `count` cells of `cellSize` from `start`, in ascending or descending order
  bool isAxis(std::vector<double> values, int count, double start, double cellSize) {
    if ((int)values.size() != count) return false;
    if (count > 1 && values[0] > values[1]) values = std::vector<double>(values.rbegin(), values.rend());
    for (int j = 0; j < count; j++) {
      if (fabs(values[j] - (start + (j + 0.5) * cellSize)) > 1e-9) return false;
    }
    return true;
  }

  // The column or row of the source grid with its centre at a native coordinate
  int cellWithCentreAt(double coordinate, double start) { return (int)std::lround((coordinate - start) / CELLSIZE - 0.5); }

  // With the projection of the source grid, every value must be the value of the native cell with its centre at that position
  bool hasTheNativeCellsAtItsPositions(const Coverage &coverage) {
    for (size_t row = 0; row < coverage.y.size(); row++) {
      for (size_t column = 0; column < coverage.x.size(); column++) {
        int sourceColumn = cellWithCentreAt(coverage.x[column], LEFT), sourceRow = cellWithCentreAt(coverage.y[row], BOTTOM);
        // The position is the centre of that cell
        if (fabs(coverage.x[column] - (LEFT + (sourceColumn + 0.5) * CELLSIZE)) > 1e-9 || fabs(coverage.y[row] - (BOTTOM + (sourceRow + 0.5) * CELLSIZE)) > 1e-9) return false;
        if (coverage.at(row, column) != sourceRow * 100 + sourceColumn) return false;
      }
    }
    return true;
  }

  // Longitude/latitude to the position in the source grid, in cells from its lower left corner. Written out here, so the
  // check does not use the projection code that is tested.
  void toSourceCells(double longitude, double latitude, double &cellX, double &cellY) {
    const double toRadians = M_PI / 180;
    double phi = latitude * toRadians, polePhi = POLE_LATITUDE * toRadians, lambda = (longitude - POLE_LONGITUDE) * toRadians;
    double rotatedLatitude = asin(sin(phi) * sin(polePhi) + cos(phi) * cos(polePhi) * cos(lambda)) / toRadians;
    double rotatedLongitude = atan2(-cos(phi) * sin(lambda), sin(phi) * cos(polePhi) - cos(phi) * sin(polePhi) * cos(lambda)) / toRadians;
    cellX = (rotatedLongitude - LEFT) / CELLSIZE;
    cellY = (rotatedLatitude - BOTTOM) / CELLSIZE;
  }

  // The value of the source cell at a position in cells, NAN outside the grid
  float sourceValueAt(double cellX, double cellY) {
    double column = floor(cellX), row = floor(cellY);
    if (column < 0 || column >= COLUMNS || row < 0 || row >= ROWS) return NAN;
    return row * 100 + column;
  }

  bool same(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

  struct SamplingResult {
    int positions = 0, clearOfEdges = 0, withValue = 0;
    int wrongClearOfEdges = 0; // Further than `edge` of a cell from a cell edge, and not the source cell at that position
    int wrongNearAnEdge = 0;   // Near a cell edge, and not the cell on either side of that edge
  };

  // In longitude/latitude every value must be the value of the source cell that its position lies in, and a position outside the
  // source grid must have no value. The warper draws every source cell with straight edges between its corners, while the edges of
  // a rotated pole cell are a little curved in longitude/latitude: within `edge` of a cell from a cell edge, the cell on the other
  // side of that edge is also right.
  SamplingResult checkSampling(const Coverage &coverage, double edge) {
    SamplingResult result;
    for (size_t row = 0; row < coverage.y.size(); row++) {
      for (size_t column = 0; column < coverage.x.size(); column++) {
        double cellX, cellY;
        toSourceCells(coverage.x[column], coverage.y[row], cellX, cellY);
        float value = coverage.at(row, column);
        result.positions++;
        if (!std::isnan(value)) result.withValue++;
        double fractionX = cellX - floor(cellX), fractionY = cellY - floor(cellY);
        double distanceToEdge = std::min(std::min(fractionX, 1 - fractionX), std::min(fractionY, 1 - fractionY));
        if (distanceToEdge > edge) {
          result.clearOfEdges++;
          if (!same(value, sourceValueAt(cellX, cellY))) result.wrongClearOfEdges++;
          continue;
        }
        bool eitherSide = false;
        for (double shiftX : {-edge, 0.0, edge}) {
          for (double shiftY : {-edge, 0.0, edge}) eitherSide = eitherSide || same(value, sourceValueAt(cellX + shiftX, cellY + shiftY));
        }
        if (!eitherSide) result.wrongNearAnEdge++;
      }
    }
    return result;
  }
} // namespace

// Without reprojection and with as many pixels as cells, every pixel is a source cell. This is the EDR cube with crs=native, which
// snaps the bbox -0.77,-0.47,0.77,0.47 to the 16 x 10 cells that intersect it.
TEST(CNetCDFDataWriter, nativeGridKeepsEveryCell) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.5, .right = 0.8, .top = 0.5, .width = 16, .height = 10});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 16, -0.8, 0.1));
  CHECK(isAxis(coverage.y, 10, -0.5, 0.1));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
}

// Fewer pixels than cells, without reprojection: every pixel is the source cell at its centre. With an odd number of cells per
// pixel that is the middle cell of each block: here every 3rd cell, columns 3, 6, 9, 12 and 15 and rows 3, 6 and 9 (EDR cube with
// crs=native and resolution-x=6&resolution-y=4).
TEST(CNetCDFDataWriter, nativeGridTakesTheMiddleCellOfEachBlock) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.5, .right = 0.7, .top = 0.4, .width = 5, .height = 3});
  CHECK(coverage.ok);
  // Cells of 3 native cells, with their centres on the centres of columns 3, 6, .. and rows 3, 6, ..
  CHECK(isAxis(coverage.x, 5, -0.8, 0.3));
  CHECK(isAxis(coverage.y, 3, -0.5, 0.3));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
  LONGS_EQUAL(3, cellWithCentreAt(coverage.x[0] < coverage.x[1] ? coverage.x[0] : coverage.x[4], LEFT));
}

// With an even number of cells per pixel the centre of a block is a cell edge. EDR starts the bbox half a cell earlier, so that the
// pixel centres are cell centres again: here blocks of 3 x 2 cells, columns 3, 6, 9, 12 and 15 and rows 2, 4, 6, 8 and 10 (EDR cube
// with crs=native and resolution_x=0.32&resolution_y=0.2).
TEST(CNetCDFDataWriter, nativeGridWithAnEvenNumberOfCellsPerPixel) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.55, .right = 0.7, .top = 0.45, .width = 5, .height = 5});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 5, -0.8, 0.3));
  CHECK(isAxis(coverage.y, 5, -0.55, 0.2));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
}

// A CRS and a BBOX without WIDTH, HEIGHT, RESX or RESY: the cell size is the extent of the whole source grid in that CRS, divided by
// its number of cells. Here 3.2996 / 20 = 0.165 degrees longitude and 1.411 / 14 = 0.1008 degrees latitude, so the bbox of 1.2 x 0.8
// degrees gets 7.3 x 7.9 cells, rounded to 7 x 8. The cells then fill the bbox.
TEST(CNetCDFDataWriter, defaultGridInAnotherCrs) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.4, .bottom = 51.6, .right = 5.6, .top = 52.4});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 7, 4.4, 1.2 / 7));
  CHECK(isAxis(coverage.y, 8, 51.6, 0.8 / 8));
}

// WIDTH and HEIGHT divide the bbox: 6 x 4 cells of 0.2 degrees, with their centres half a cell inside the bbox (EDR cube with
// resolution-x=6&resolution-y=4).
TEST(CNetCDFDataWriter, widthAndHeightDivideTheBbox) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.4, .bottom = 51.6, .right = 5.6, .top = 52.4, .width = 6, .height = 4});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 6, 4.4, 0.2));
  CHECK(isAxis(coverage.y, 4, 51.6, 0.2));
}

// RESX and RESY give the number of cells, rounded to the nearest whole number: 1.2 / 0.25 = 4.8 is 5 and 0.8 / 0.25 = 3.2 is 3. The
// cells then fill the bbox, so they are 0.24 x 0.267 degrees (EDR cube with resolution_x=0.25&resolution_y=0.25).
TEST(CNetCDFDataWriter, cellSizeIsRoundedToAWholeNumberOfCells) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.4, .bottom = 51.6, .right = 5.6, .top = 52.4, .resX = 0.25, .resY = 0.25});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 5, 4.4, 1.2 / 5));
  CHECK(isAxis(coverage.y, 3, 51.6, 0.8 / 3));
}

// Reprojection is nearest neighbour: every value is the value of the source cell at its position.
TEST(CNetCDFDataWriter, reprojectionTakesTheSourceCellAtEachPosition) {
  // The bbox of the figures, shifted 0.03 degrees: with the bbox itself most positions of a coarse grid lie on a cell edge
  for (int size : {1, 25}) {
    Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.43, .bottom = 51.63, .right = 5.63, .top = 52.43, .width = 6 * size, .height = 4 * size});
    CHECK(coverage.ok);
    SamplingResult result = checkSampling(coverage, 0.02);
    LONGS_EQUAL(24 * size * size, result.positions);
    LONGS_EQUAL(result.positions, result.withValue);
    LONGS_EQUAL(0, result.wrongClearOfEdges);
    LONGS_EQUAL(0, result.wrongNearAnEdge);
    CHECK(result.clearOfEdges > result.positions / 2);
  }
}

// A bbox larger than the source grid: positions outside the source grid have no value.
TEST(CNetCDFDataWriter, reprojectionHasNoValuesOutsideTheSourceGrid) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 3, .bottom = 51, .right = 7, .top = 53, .width = 300, .height = 300});
  CHECK(coverage.ok);
  SamplingResult result = checkSampling(coverage, 0.02);
  LONGS_EQUAL(90000, result.positions);
  LONGS_EQUAL(0, result.wrongClearOfEdges);
  LONGS_EQUAL(0, result.wrongNearAnEdge);
  // The source grid covers a part of the bbox
  CHECK(result.withValue > 20000 && result.withValue < 70000);
}

// A bbox in longitude and latitude beyond 180 degrees east or west: the world repeats there, so the source grid is found a whole
// turn further too. Here the source grid, which lies around 5 degrees east, is asked for at 365 and at -355 degrees, and in a bbox
// of more than one turn, which holds it twice.
TEST(CNetCDFDataWriter, reprojectionBeyond180DegreesGoesAroundTheWorld) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 3, .bottom = 51, .right = 7, .top = 53, .width = 200, .height = 100});
  CHECK(coverage.ok);
  for (double turn : {360.0, -360.0}) {
    Coverage turned = getCoverage({.crs = "EPSG:4326", .left = 3 + turn, .bottom = 51, .right = 7 + turn, .top = 53, .width = 200, .height = 100});
    CHECK(turned.ok);
    CHECK(isAxis(turned.x, 200, 3 + turn, 0.02));
    SamplingResult result = checkSampling(turned, 0.02);
    LONGS_EQUAL(0, result.wrongClearOfEdges);
    LONGS_EQUAL(0, result.wrongNearAnEdge);
    CHECK(result.withValue > 5000);
    // The same values as without the turn
    int different = 0;
    for (size_t j = 0; j < coverage.values.size(); j++) {
      if (!same(coverage.values[j], turned.values[j])) different++;
    }
    LONGS_EQUAL(0, different);
  }

  Coverage twice = getCoverage({.crs = "EPSG:4326", .left = 0, .bottom = 51, .right = 370, .top = 53, .width = 3700, .height = 20});
  CHECK(twice.ok);
  SamplingResult result = checkSampling(twice, 0.02);
  LONGS_EQUAL(0, result.wrongClearOfEdges);
  LONGS_EQUAL(0, result.wrongNearAnEdge);
  // The grid at 3.5 to 6.8 degrees east, and once more at 363.5 to 366.8
  int withValueInTheFirstTurn = 0, withValueInTheSecondTurn = 0;
  for (size_t row = 0; row < twice.y.size(); row++) {
    for (size_t column = 0; column < twice.x.size(); column++) {
      if (std::isnan(twice.at(row, column))) continue;
      (twice.x[column] < 180 ? withValueInTheFirstTurn : withValueInTheSecondTurn)++;
    }
  }
  CHECK(withValueInTheFirstTurn > 200);
  CHECK(withValueInTheSecondTurn > 200);
}

// The same in Mercator, where the world ends at 20037508 m east and west and repeats beyond that: the source grid is asked for a
// whole world further, and in a bbox that holds it twice.
TEST(CNetCDFDataWriter, reprojectionBeyondTheEdgeOfMercatorGoesAroundTheWorld) {
  const double radius = 6378137.0, world = 2 * M_PI * radius;
  auto mercatorX = [world](double longitude) { return longitude / 360 * world; };
  auto mercatorY = [radius](double latitude) { return radius * log(tan(M_PI / 4 + latitude * M_PI / 360)); };
  // The positions in longitude and latitude, for the check of the values. Written out here, so the check does not use the
  // projection code that is tested.
  auto inLongitudeAndLatitude = [radius, world](Coverage coverage) {
    for (double &x : coverage.x) x = x / world * 360;
    for (double &y : coverage.y) y = (2 * atan(exp(y / radius)) - M_PI / 2) * 180 / M_PI;
    return coverage;
  };

  Coverage coverage = getCoverage({.crs = "EPSG:3857", .left = mercatorX(3), .bottom = mercatorY(51), .right = mercatorX(7), .top = mercatorY(53), .width = 200, .height = 160});
  CHECK(coverage.ok);
  for (double turn : {360.0, -360.0}) {
    Coverage turned =
        getCoverage({.crs = "EPSG:3857", .left = mercatorX(3 + turn), .bottom = mercatorY(51), .right = mercatorX(7 + turn), .top = mercatorY(53), .width = 200, .height = 160});
    CHECK(turned.ok);
    CHECK(turned.x.size() == 200 && fabs(std::min(turned.x.front(), turned.x.back()) - (mercatorX(3 + turn) + (mercatorX(7) - mercatorX(3)) / 400)) < 1e-3);
    SamplingResult result = checkSampling(inLongitudeAndLatitude(turned), 0.02);
    LONGS_EQUAL(0, result.wrongClearOfEdges);
    LONGS_EQUAL(0, result.wrongNearAnEdge);
    CHECK(result.withValue > 8000);
    // The same values as without the turn
    int different = 0;
    for (size_t j = 0; j < coverage.values.size(); j++) {
      if (!same(coverage.values[j], turned.values[j])) different++;
    }
    LONGS_EQUAL(0, different);
  }

  Coverage twice = getCoverage({.crs = "EPSG:3857", .left = mercatorX(0), .bottom = mercatorY(51), .right = mercatorX(370), .top = mercatorY(53), .width = 3700, .height = 32});
  CHECK(twice.ok);
  SamplingResult result = checkSampling(inLongitudeAndLatitude(twice), 0.02);
  LONGS_EQUAL(0, result.wrongClearOfEdges);
  LONGS_EQUAL(0, result.wrongNearAnEdge);
  int withValueInTheFirstWorld = 0, withValueInTheSecondWorld = 0;
  for (size_t row = 0; row < twice.y.size(); row++) {
    for (size_t column = 0; column < twice.x.size(); column++) {
      if (std::isnan(twice.at(row, column))) continue;
      (twice.x[column] < world / 2 ? withValueInTheFirstWorld : withValueInTheSecondWorld)++;
    }
  }
  CHECK(withValueInTheFirstWorld > 300);
  CHECK(withValueInTheSecondWorld > 300);
}

namespace {
  // A small grid with 2 time steps and 3 levels, for the order of the dimensions of the output. Every value tells its time step,
  // level and cell: time * 1000 + level * 100 + row * 10 + column. It has enough cells for a request of a few of them to read a
  // part of the grid only: 9 x 8 cells of 0.1 degrees.
  const int LEVEL_COLUMNS = 9, LEVEL_ROWS = 8, TIMES = 2, LEVELS = 3;
  const double LEVEL_CELLSIZE = 0.1, LEVEL_LEFT = -0.45, LEVEL_BOTTOM = -0.4;
  const char *TIME_VALUES[] = {"2026-01-01T00:00:00Z", "2026-01-01T01:00:00Z"};
  const char *LEVEL_VALUES[] = {"10", "20", "30"};

  float levelValue(int time, int level, int row, int column) { return time * 1000 + level * 100 + row * 10 + column; }

  // The order in which the file stores the dimensions of the variable
  enum StoredOrder { TimeHeightYX, HeightTimeYX, TimeHeightXY };

  std::string levelsGridFile(StoredOrder order) {
    bool levelBeforeTime = order == HeightTimeYX, xBeforeY = order == TimeHeightXY;
    std::string fileName = testDirectory() + "/levels_" + std::to_string(order) + ".nc";
    if (std::filesystem::exists(fileName)) return fileName;
    CDFObject cdfObject;
    auto addAxis = [&cdfObject](const char *name, const char *standardName, const char *units, std::vector<double> values) {
      CDF::Dimension *dimension = new CDF::Dimension(name, values.size());
      cdfObject.addDimension(dimension);
      CDF::Variable *variable = new CDF::Variable(name, CDF_DOUBLE, {dimension}, true);
      cdfObject.addVariable(variable);
      variable->setAttributeText("standard_name", standardName);
      if (units != nullptr) variable->setAttributeText("units", units);
      variable->allocateData(values.size());
      for (size_t j = 0; j < values.size(); j++) ((double *)variable->data)[j] = values[j];
      return dimension;
    };
    std::vector<double> xValues, yValues;
    for (int column = 0; column < LEVEL_COLUMNS; column++) xValues.push_back(LEVEL_LEFT + (column + 0.5) * LEVEL_CELLSIZE);
    for (int row = 0; row < LEVEL_ROWS; row++) yValues.push_back(LEVEL_BOTTOM + (row + 0.5) * LEVEL_CELLSIZE);
    CDF::Dimension *dimensionX = addAxis("x", "projection_x_coordinate", nullptr, xValues);
    CDF::Dimension *dimensionY = addAxis("y", "projection_y_coordinate", nullptr, yValues);
    CDF::Dimension *dimensionTime = addAxis("time", "time", TIME_UNITS, {0, 1});
    CDF::Dimension *dimensionHeight = addAxis("height", "height", "m", {10, 20, 30});

    CDF::Variable *crs = new CDF::Variable("crs", CDF_CHAR, {}, false);
    cdfObject.addVariable(crs);
    crs->setAttributeText("grid_mapping_name", "rotated_latitude_longitude");
    crs->setAttribute("grid_north_pole_latitude", CDF_DOUBLE, POLE_LATITUDE);
    crs->setAttribute("grid_north_pole_longitude", CDF_DOUBLE, POLE_LONGITUDE);
    crs->allocateData(1);
    ((char *)crs->data)[0] = 0;

    std::vector<CDF::Dimension *> dimensions = {dimensionTime, dimensionHeight, dimensionY, dimensionX};
    if (levelBeforeTime) dimensions = {dimensionHeight, dimensionTime, dimensionY, dimensionX};
    if (xBeforeY) dimensions = {dimensionTime, dimensionHeight, dimensionX, dimensionY};
    CDF::Variable *cell = new CDF::Variable("cell", CDF_FLOAT, dimensions, false);
    cdfObject.addVariable(cell);
    cell->setAttributeText("grid_mapping", "crs");
    cell->setAttributeText("units", "1");
    cell->allocateData(TIMES * LEVELS * LEVEL_ROWS * LEVEL_COLUMNS);
    for (int time = 0; time < TIMES; time++) {
      for (int level = 0; level < LEVELS; level++) {
        for (int row = 0; row < LEVEL_ROWS; row++) {
          for (int column = 0; column < LEVEL_COLUMNS; column++) {
            int step = levelBeforeTime ? level * TIMES + time : time * LEVELS + level;
            int cellInStep = xBeforeY ? column * LEVEL_ROWS + row : row * LEVEL_COLUMNS + column;
            ((float *)cell->data)[step * LEVEL_ROWS * LEVEL_COLUMNS + cellInStep] = levelValue(time, level, row, column);
          }
        }
      }
    }
    CDFNetCDFWriter writer(&cdfObject);
    writer.setNetCDFMode(4);
    return writer.write(fileName.c_str()) == 0 ? fileName : "";
  }

  // Writes all time steps and levels of the grid above without reprojection, and checks every value at the place that the
  // dimensions of the output variable give it. Returns the names of those dimensions, or a description of what is wrong.
  // The request is for `columns` x `rows` cells from firstColumn and firstRow: the whole grid, or a part of it.
  std::string writeAllTimesAndLevels(StoredOrder order, int firstColumn = 0, int firstRow = 0, int columns = LEVEL_COLUMNS, int rows = LEVEL_ROWS) {
    std::string sourceFile = levelsGridFile(order);
    if (sourceFile.empty()) return "no source file";
    std::string directory = testDirectory();

    CServerConfig config;
    std::string configuration = "<Configuration><TempDir value=\"" + directory +
                                "\"/>"
                                "<Legend name=\"gray\" type=\"colorRange\"><palette index=\"0\" red=\"0\" green=\"0\" blue=\"0\"/>"
                                "<palette index=\"240\" red=\"255\" green=\"255\" blue=\"255\"/></Legend>"
                                "<Style name=\"cells\"><Legend>gray</Legend></Style>"
                                "<Layer type=\"database\"><Name>cell</Name><Styles>cells</Styles><FilePath>" +
                                sourceFile +
                                "</FilePath><Variable>cell</Variable><Dimension name=\"time\" units=\"ISO8601\">time</Dimension>"
                                "<Dimension name=\"height\" units=\"m\" type=\"vertical\">elevation</Dimension></Layer></Configuration>";
    if (parseConfig(&config, configuration, "test") != 0) return "configuration not parsed";
    CServerParams srvParam;
    srvParam.cfg = &config.Configuration[0];

    // The data source with a step for every time and level, as a request for all of them gives
    CDataSource dataSource;
    dataSource.setCFGLayer(&srvParam, &srvParam.cfg->Layer[0], 0);
    for (int time = 0; time < TIMES; time++) {
      for (int level = 0; level < LEVELS; level++) {
        dataSource.addStep(sourceFile);
        dataSource.getCDFDims()->push_back({.name = "time", .value = TIME_VALUES[time], .index = (size_t)time});
        dataSource.getCDFDims()->push_back({.name = "height", .value = LEVEL_VALUES[level], .index = (size_t)level});
      }
    }
    COGCDims timeDimension = makeTimeBasedOGCDim("time", "*");
    timeDimension.uniqueValues = {TIME_VALUES[0], TIME_VALUES[1]};
    dataSource.requiredDims.push_back(timeDimension);
    dataSource.requiredDims.push_back(
        {.name = "elevation", .queryValue = "*", .value = "*", .netCDFDimName = "height", .uniqueValues = {LEVEL_VALUES[0], LEVEL_VALUES[1], LEVEL_VALUES[2]}});
    dataSource.setTimeStep(0);
    {
      CDataReader reader;
      reader.silent = true;
      if (reader.open(&dataSource, CNETCDFREADER_MODE_OPEN_HEADER) != 0) return "source not opened";
    }

    srvParam.WCS_GoNative = 0;
    srvParam.geoParams.crs = dataSource.nativeProj4;
    srvParam.responceCrs = srvParam.geoParams.crs;
    double bbox[] = {LEVEL_LEFT + firstColumn * LEVEL_CELLSIZE, LEVEL_BOTTOM + firstRow * LEVEL_CELLSIZE, LEVEL_LEFT + (firstColumn + columns) * LEVEL_CELLSIZE,
                     LEVEL_BOTTOM + (firstRow + rows) * LEVEL_CELLSIZE};
    srvParam.geoParams.bbox = bbox;
    srvParam.dFound_BBOX = 1;
    srvParam.geoParams.width = columns;
    srvParam.geoParams.height = rows;
    srvParam.dFound_WidthOrHeight = true;

    std::string outputFile = directory + "/levels_coverage.nc";
    {
      CNetCDFDataWriter writer;
      writer.silent = true;
      std::vector<CDataSource *> dataSources = {&dataSource};
      if (writer.init(&srvParam, &dataSource, dataSource.getNumTimeSteps()) != 0) return "writer not initialized";
      for (int step = 0; step < dataSource.getNumTimeSteps(); step++) {
        dataSource.setTimeStep(step);
        if (writer.addData(dataSources) != 0) return "data not added";
      }
      if (writer.writeFile(outputFile.c_str(), -1, false) != 0) return "output not written";
    }
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(sourceFile.c_str());

    CDFNetCDFReader reader;
    CDFObject cdfObject;
    cdfObject.attachCDFReader(&reader);
    if (reader.open(outputFile.c_str()) != 0) return "output not opened";
    CDF::Variable *cell = cdfObject.getVariableNE("cell"), *y = cdfObject.getVariableNE("y");
    if (cell == nullptr || y == nullptr || cell->readData(CDF_FLOAT) != 0 || y->readData(CDF_DOUBLE) != 0) return "output not read";
    std::string names;
    std::vector<size_t> sizes;
    for (auto dimension : cell->dimensionlinks) {
      names += (names.empty() ? "" : ",") + dimension->name;
      sizes.push_back(dimension->getSize());
    }
    if (names != "time,height,y,x" && names != "height,time,y,x") return "dimensions " + names;
    bool timeFirst = names == "time,height,y,x";
    if (cell->getSize() != (size_t)(TIMES * LEVELS * rows * columns)) return "wrong number of values";
    // The rows of the output run from north to south or from south to north
    bool northFirst = rows > 1 && ((double *)y->data)[0] > ((double *)y->data)[1];
    for (int time = 0; time < TIMES; time++) {
      for (int level = 0; level < LEVELS; level++) {
        for (int row = 0; row < rows; row++) {
          for (int column = 0; column < columns; column++) {
            int step = timeFirst ? time * LEVELS + level : level * TIMES + time;
            float value = ((float *)cell->data)[(step * rows + (northFirst ? rows - 1 - row : row)) * columns + column];
            if (value != levelValue(time, level, firstRow + row, firstColumn + column)) {
              return "dimensions " + names + ": time " + std::to_string(time) + " level " + std::to_string(level) + " has the value " + std::to_string((int)value);
            }
          }
        }
      }
    }
    return names;
  }
} // namespace

// More than one time step and more than one level: every value is at the place that the dimensions of the output variable give it,
// whatever the order in which the file stores those dimensions. The output has them in the order of the dimensions of the layer.
TEST(CNetCDFDataWriter, timeAndLevelValuesAreWhereTheDimensionsSay) {
  CHECK_EQUAL(std::string("time,height,y,x"), writeAllTimesAndLevels(TimeHeightYX));
  // The file has the level before the time. Before, the output had the dimensions of the file with the values in another order.
  CHECK_EQUAL(std::string("time,height,y,x"), writeAllTimesAndLevels(HeightTimeYX));
  // The file has x before y. Before, the output had time and height swapped instead of x and y.
  CHECK_EQUAL(std::string("time,height,y,x"), writeAllTimesAndLevels(TimeHeightXY));
}

// The same for a few cells of the grid, of which only a part is read then. The first time step and level in a file find that part;
// the next ones in the same file read the same part, without opening the header for the whole grid again. Every level and time
// step has its own values, at the cells that were asked for.
TEST(CNetCDFDataWriter, timeAndLevelValuesOfAPartOfTheGrid) {
  for (StoredOrder order : {TimeHeightYX, HeightTimeYX, TimeHeightXY}) {
    // One cell, as for a sounding, and 2 x 3 cells
    CHECK_EQUAL(std::string("time,height,y,x"), writeAllTimesAndLevels(order, 6, 2, 1, 1));
    CHECK_EQUAL(std::string("time,height,y,x"), writeAllTimesAndLevels(order, 1, 4, 2, 3));
  }
}
