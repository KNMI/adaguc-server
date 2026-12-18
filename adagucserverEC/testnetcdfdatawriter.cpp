// Tests of the destination grid and the sampling of CNetCDFDataWriter (WCS GetCoverage as NetCDF, EDR cube). The source is a
// rotated pole grid of 20 x 14 cells in which every cell holds row * 100 + column.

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
  const char *TIME_UNITS = "hours since 2026-01-01 00:00:00";
  const char *TIME_VALUES[] = {"2026-01-01T00:00:00Z", "2026-01-01T01:00:00Z"};
  const char *LEVEL_VALUES[] = {"10", "20", "30"};

  // The order in which a file stores the dimensions of the variable
  enum StoredOrder { TimeHeightYX, HeightTimeYX, TimeHeightXY };

  // A rotated pole grid of cells of CELLSIZE, in which every cell holds cellValue
  struct SourceGrid {
    int columns, rows;
    double left, bottom;       // Outer edges, in rotated degrees
    int times = 1, levels = 0; // Without levels the file has no height dimension
    StoredOrder order = TimeHeightYX;
  };
  const SourceGrid CELLS = {.columns = COLUMNS, .rows = ROWS, .left = LEFT, .bottom = BOTTOM};

  float cellValue(int time, int level, int row, int column) { return time * 1000000 + level * 10000 + row * 100 + column; }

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

  // Writes a source grid once, and returns its file name
  std::string sourceGridFile(const SourceGrid &grid) {
    std::string fileName = testDirectory() + "/source_" + std::to_string(grid.columns) + "x" + std::to_string(grid.rows) + "_" + std::to_string(grid.order) + ".nc";
    if (std::filesystem::exists(fileName)) return fileName;

    CDFObject cdfObject;
    // An axis with the values start + (j + offset) * step
    auto addAxis = [&cdfObject](const char *name, const char *standardName, const char *units, int size, double start, double step, double offset) {
      CDF::Dimension *dimension = new CDF::Dimension(name, size);
      cdfObject.addDimension(dimension);
      CDF::Variable *variable = new CDF::Variable(name, CDF_DOUBLE, {dimension}, true);
      cdfObject.addVariable(variable);
      variable->setAttributeText("standard_name", standardName);
      if (units != nullptr) variable->setAttributeText("units", units);
      variable->allocateData(size);
      for (int j = 0; j < size; j++) ((double *)variable->data)[j] = start + (j + offset) * step;
      return dimension;
    };
    CDF::Dimension *x = addAxis("x", "projection_x_coordinate", nullptr, grid.columns, grid.left, CELLSIZE, 0.5);
    CDF::Dimension *y = addAxis("y", "projection_y_coordinate", nullptr, grid.rows, grid.bottom, CELLSIZE, 0.5);
    std::vector<CDF::Dimension *> dimensions = {addAxis("time", "time", TIME_UNITS, grid.times, 0, 1, 0)};
    if (grid.levels > 0) dimensions.push_back(addAxis("height", "height", "m", grid.levels, 10, 10, 0));
    if (grid.order == HeightTimeYX) std::swap(dimensions[0], dimensions[1]);
    dimensions.push_back(grid.order == TimeHeightXY ? x : y);
    dimensions.push_back(grid.order == TimeHeightXY ? y : x);

    CDF::Variable *crs = new CDF::Variable("crs", CDF_CHAR, {}, false);
    cdfObject.addVariable(crs);
    crs->setAttributeText("grid_mapping_name", "rotated_latitude_longitude");
    crs->setAttribute("grid_north_pole_latitude", CDF_DOUBLE, POLE_LATITUDE);
    crs->setAttribute("grid_north_pole_longitude", CDF_DOUBLE, POLE_LONGITUDE);
    crs->allocateData(1);
    ((char *)crs->data)[0] = 0;

    CDF::Variable *cell = new CDF::Variable("cell", CDF_FLOAT, dimensions, false);
    cdfObject.addVariable(cell);
    cell->setAttributeText("grid_mapping", "crs");
    cell->setAttributeText("units", "1");
    const int levels = std::max(grid.levels, 1), cells = grid.rows * grid.columns;
    cell->allocateData(grid.times * levels * cells);
    for (int time = 0; time < grid.times; time++) {
      for (int level = 0; level < levels; level++) {
        for (int row = 0; row < grid.rows; row++) {
          for (int column = 0; column < grid.columns; column++) {
            int step = grid.order == HeightTimeYX ? level * grid.times + time : time * levels + level;
            int cellInStep = grid.order == TimeHeightXY ? column * grid.rows + row : row * grid.columns + column;
            ((float *)cell->data)[step * cells + cellInStep] = cellValue(time, level, row, column);
          }
        }
      }
    }

    CDFNetCDFWriter writer(&cdfObject);
    writer.setNetCDFMode(4);
    return writer.write(fileName.c_str()) == 0 ? fileName : "";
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
    std::string dimensions;    // The names of the dimensions of the variable
    std::vector<double> x, y;  // Cell centres, y in the order of the file
    std::vector<float> values; // For every time step and level: rows of y by columns of x
    float at(size_t row, size_t column, size_t step = 0) const { return values[(step * y.size() + row) * x.size() + column]; }
  };

  // Writes all time steps and levels of a source grid with CNetCDFDataWriter
  Coverage getCoverage(const CoverageRequest &request, const SourceGrid &grid = CELLS) {
    Coverage coverage;
    std::string sourceFile = sourceGridFile(grid), directory = testDirectory();
    if (sourceFile.empty()) return coverage;
    const int levels = std::max(grid.levels, 1);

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
                                sourceFile + "</FilePath><Variable>cell</Variable><Dimension name=\"time\" units=\"ISO8601\">time</Dimension>" +
                                (grid.levels > 0 ? "<Dimension name=\"height\" units=\"m\" type=\"vertical\">elevation</Dimension>" : "") + "</Layer></Configuration>";
    if (parseConfig(&config, configuration, "test") != 0) return coverage;
    CServerParams srvParam;
    srvParam.cfg = &config.Configuration[0];

    // The data source of the layer, with a step for every time and level. With configured dimensions the layer needs no database.
    CDataSource dataSource;
    dataSource.setCFGLayer(&srvParam, &srvParam.cfg->Layer[0], 0);
    for (int time = 0; time < grid.times; time++) {
      for (int level = 0; level < levels; level++) {
        dataSource.addStep(sourceFile);
        dataSource.getCDFDims()->push_back({.name = "time", .value = TIME_VALUES[time], .index = (size_t)time});
        if (grid.levels > 0) dataSource.getCDFDims()->push_back({.name = "height", .value = LEVEL_VALUES[level], .index = (size_t)level});
      }
    }
    COGCDims timeDimension = makeTimeBasedOGCDim("time", grid.times == 1 ? TIME_VALUES[0] : "*");
    timeDimension.uniqueValues.assign(TIME_VALUES, TIME_VALUES + grid.times);
    dataSource.requiredDims.push_back(timeDimension);
    if (grid.levels > 0) {
      dataSource.requiredDims.push_back(
          {.name = "elevation", .queryValue = "*", .value = "*", .netCDFDimName = "height", .uniqueValues = std::vector<std::string>(LEVEL_VALUES, LEVEL_VALUES + grid.levels)});
    }
    dataSource.setTimeStep(0);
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
      if (writer.init(&srvParam, &dataSource, dataSource.getNumTimeSteps()) != 0) return coverage;
      for (int step = 0; step < dataSource.getNumTimeSteps(); step++) {
        dataSource.setTimeStep(step);
        if (writer.addData(dataSources) != 0) return coverage;
      }
      if (writer.writeFile(outputFile.c_str(), -1, false) != 0) return coverage;
    }
    CDFObjectStore::getCDFObjectStore()->deleteCDFObject(sourceFile.c_str());

    CDFNetCDFReader reader;
    CDFObject cdfObject;
    cdfObject.attachCDFReader(&reader);
    if (reader.open(outputFile.c_str()) != 0) return coverage;
    CDF::Variable *x = cdfObject.getVariableNE("x"), *y = cdfObject.getVariableNE("y"), *cell = cdfObject.getVariableNE("cell");
    if (x == nullptr || y == nullptr || cell == nullptr) return coverage;
    if (x->readData(CDF_DOUBLE) != 0 || y->readData(CDF_DOUBLE) != 0 || cell->readData(CDF_FLOAT) != 0) return coverage;
    for (auto dimension : cell->dimensionlinks) coverage.dimensions += (coverage.dimensions.empty() ? "" : ",") + dimension->name;
    coverage.x.assign((double *)x->data, (double *)x->data + x->getSize());
    coverage.y.assign((double *)y->data, (double *)y->data + y->getSize());
    coverage.values.assign((float *)cell->data, (float *)cell->data + cell->getSize());
    coverage.ok = coverage.values.size() == grid.times * levels * coverage.x.size() * coverage.y.size();
    return coverage;
  }

  // The values of one axis, which are the centres of `count` cells of `cellSize` from `start`, in ascending or descending order
  bool isAxis(std::vector<double> values, int count, double start, double cellSize, double tolerance = 1e-9) {
    if ((int)values.size() != count) return false;
    if (count > 1 && values[0] > values[1]) values = std::vector<double>(values.rbegin(), values.rend());
    for (int j = 0; j < count; j++) {
      if (fabs(values[j] - (start + (j + 0.5) * cellSize)) > tolerance) return false;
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

  // Longitude/latitude to the position in the source grid, in cells. Written out here, so the check does not use the tested code.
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

  // Every value must be the value of the source cell at its position, and a position outside the source grid must have no value.
  // Within `edge` of a cell edge the cell on the other side is also right: the warper draws cells with straight edges.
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

  // A bbox beyond the edge of the world: the source grid, around 5 degrees east, is also found a world further east and west, and
  // twice in a bbox of more than one world. xOf and yOf give the coordinates of a longitude and a latitude, toLonLat those of a
  // coverage in longitude and latitude. Written out by the tests, so the check does not use the tested code. Returns what is wrong.
  std::string problemAroundTheWorld(const char *crs, int height, auto xOf, auto yOf, auto toLonLat) {
    auto request = [&](double west, double east, int columns, int rows) {
      return CoverageRequest{.crs = crs, .left = xOf(west), .bottom = yOf(51), .right = xOf(east), .top = yOf(53), .width = columns, .height = rows};
    };
    Coverage coverage = getCoverage(request(3, 7, 200, height));
    if (!coverage.ok) return "no coverage";
    for (double turn : {360.0, -360.0}) {
      Coverage turned = getCoverage(request(3 + turn, 7 + turn, 200, height));
      if (!turned.ok) return "no coverage a world further";
      if (!isAxis(turned.x, 200, xOf(3 + turn), (xOf(7) - xOf(3)) / 200, 1e-9 * xOf(360))) return "x is not that of the bbox";
      SamplingResult result = checkSampling(toLonLat(turned), 0.02);
      if (result.wrongClearOfEdges != 0 || result.wrongNearAnEdge != 0 || result.withValue <= 50 * height) return "wrong values a world further";
      if (!std::equal(coverage.values.begin(), coverage.values.end(), turned.values.begin(), turned.values.end(), same)) return "other values than without the turn";
    }

    Coverage twice = getCoverage(request(0, 370, 3700, height / 5));
    if (!twice.ok) return "no coverage of more than one world";
    SamplingResult result = checkSampling(toLonLat(twice), 0.02);
    if (result.wrongClearOfEdges != 0 || result.wrongNearAnEdge != 0) return "wrong values in more than one world";
    // The grid at 3.5 to 6.8 degrees east, and once more at 363.5 to 366.8
    int inTheFirstWorld = 0, inTheSecondWorld = 0;
    for (size_t row = 0; row < twice.y.size(); row++) {
      for (size_t column = 0; column < twice.x.size(); column++) {
        if (!std::isnan(twice.at(row, column))) (twice.x[column] < xOf(180) ? inTheFirstWorld : inTheSecondWorld)++;
      }
    }
    return inTheFirstWorld > 200 && inTheSecondWorld > 200 ? "" : "the grid is not found twice";
  }
} // namespace


// Without reprojection and with as many pixels as cells, every pixel is a source cell (EDR cube with crs=native)
TEST(CNetCDFDataWriter, nativeGridKeepsEveryCell) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.5, .right = 0.8, .top = 0.5, .width = 16, .height = 10});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 16, -0.8, 0.1));
  CHECK(isAxis(coverage.y, 10, -0.5, 0.1));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
}

// Fewer pixels than cells, without reprojection: every pixel is the source cell at its centre, here every 3rd cell
TEST(CNetCDFDataWriter, nativeGridTakesTheMiddleCellOfEachBlock) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.5, .right = 0.7, .top = 0.4, .width = 5, .height = 3});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 5, -0.8, 0.3));
  CHECK(isAxis(coverage.y, 3, -0.5, 0.3));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
  LONGS_EQUAL(3, cellWithCentreAt(coverage.x[0] < coverage.x[1] ? coverage.x[0] : coverage.x[4], LEFT));
}

// An even number of cells per pixel in y, with the bbox half a cell earlier so that pixel centres are cell centres, as EDR does
TEST(CNetCDFDataWriter, nativeGridWithAnEvenNumberOfCellsPerPixel) {
  Coverage coverage = getCoverage({.crs = NATIVE, .left = -0.8, .bottom = -0.55, .right = 0.7, .top = 0.45, .width = 5, .height = 5});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 5, -0.8, 0.3));
  CHECK(isAxis(coverage.y, 5, -0.55, 0.2));
  CHECK(hasTheNativeCellsAtItsPositions(coverage));
}

// A CRS and a BBOX without WIDTH, HEIGHT, RESX or RESY: the cell size is that of the source grid in that CRS, here 7 x 8 cells
TEST(CNetCDFDataWriter, defaultGridInAnotherCrs) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.4, .bottom = 51.6, .right = 5.6, .top = 52.4});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 7, 4.4, 1.2 / 7));
  CHECK(isAxis(coverage.y, 8, 51.6, 0.8 / 8));
}

// WIDTH and HEIGHT divide the bbox: 6 x 4 cells of 0.2 degrees
TEST(CNetCDFDataWriter, widthAndHeightDivideTheBbox) {
  Coverage coverage = getCoverage({.crs = "EPSG:4326", .left = 4.4, .bottom = 51.6, .right = 5.6, .top = 52.4, .width = 6, .height = 4});
  CHECK(coverage.ok);
  CHECK(isAxis(coverage.x, 6, 4.4, 0.2));
  CHECK(isAxis(coverage.y, 4, 51.6, 0.2));
}

// RESX and RESY give the number of cells, rounded to a whole number: 1.2 / 0.25 = 4.8 is 5 and 0.8 / 0.25 = 3.2 is 3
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

// A bbox in longitude and latitude beyond 180 degrees east or west
TEST(CNetCDFDataWriter, reprojectionBeyond180DegreesGoesAroundTheWorld) {
  auto degrees = [](double value) { return value; };
  CHECK_EQUAL(std::string(""), problemAroundTheWorld("EPSG:4326", 100, degrees, degrees, [](Coverage coverage) { return coverage; }));
}

// The same in Mercator, where the world ends at 20037508 m east and west
TEST(CNetCDFDataWriter, reprojectionBeyondTheEdgeOfMercatorGoesAroundTheWorld) {
  const double radius = 6378137.0, world = 2 * M_PI * radius;
  auto mercatorX = [world](double longitude) { return longitude / 360 * world; };
  auto mercatorY = [radius](double latitude) { return radius * log(tan(M_PI / 4 + latitude * M_PI / 360)); };
  auto toLonLat = [radius, world](Coverage coverage) {
    for (double &x : coverage.x) x = x / world * 360;
    for (double &y : coverage.y) y = (2 * atan(exp(y / radius)) - M_PI / 2) * 180 / M_PI;
    return coverage;
  };
  CHECK_EQUAL(std::string(""), problemAroundTheWorld("EPSG:3857", 160, mercatorX, mercatorY, toLonLat));
}

// Several time steps and levels: the output has the dimensions in the order of the layer, whatever their order in the file
TEST(CNetCDFDataWriter, timeAndLevelValuesAreWhereTheDimensionsSay) {
  for (StoredOrder order : {TimeHeightYX, HeightTimeYX, TimeHeightXY}) {
    const SourceGrid grid = {.columns = 9, .rows = 8, .left = -0.45, .bottom = -0.4, .times = 2, .levels = 3, .order = order};
    Coverage coverage = getCoverage(
        {.crs = NATIVE, .left = grid.left, .bottom = grid.bottom, .right = grid.left + grid.columns * CELLSIZE, .top = grid.bottom + grid.rows * CELLSIZE, .width = grid.columns, .height = grid.rows},
        grid);
    CHECK(coverage.ok);
    CHECK(coverage.dimensions == "time,height,y,x");
    // The rows of the output run from north to south or from south to north
    bool northFirst = coverage.y[0] > coverage.y[1];
    int wrong = 0;
    for (int time = 0; time < grid.times; time++) {
      for (int level = 0; level < grid.levels; level++) {
        for (int row = 0; row < grid.rows; row++) {
          for (int column = 0; column < grid.columns; column++) {
            if (coverage.at(northFirst ? grid.rows - 1 - row : row, column, time * grid.levels + level) != cellValue(time, level, row, column)) wrong++;
          }
        }
      }
    }
    LONGS_EQUAL(0, wrong);
  }
}

// The same for a few cells of the grid, of which only a part is read then. The first time step and level in a file find that part;
// the next ones in the same file read the same part, without opening the header for the whole grid again.
TEST(CNetCDFDataWriter, timeAndLevelValuesOfAPartOfTheGrid) {
  struct Part {
    int firstColumn, firstRow, columns, rows;
  };
  for (StoredOrder order : {TimeHeightYX, HeightTimeYX, TimeHeightXY}) {
    // One cell, as for a sounding, and 2 x 3 cells
    for (const Part &part : {Part{6, 2, 1, 1}, Part{1, 4, 2, 3}}) {
      const SourceGrid grid = {.columns = 9, .rows = 8, .left = -0.45, .bottom = -0.4, .times = 2, .levels = 3, .order = order};
      Coverage coverage = getCoverage({.crs = NATIVE,
                                       .left = grid.left + part.firstColumn * CELLSIZE,
                                       .bottom = grid.bottom + part.firstRow * CELLSIZE,
                                       .right = grid.left + (part.firstColumn + part.columns) * CELLSIZE,
                                       .top = grid.bottom + (part.firstRow + part.rows) * CELLSIZE,
                                       .width = part.columns,
                                       .height = part.rows},
                                      grid);
      CHECK(coverage.ok);
      CHECK(coverage.dimensions == "time,height,y,x");
      // The rows of the output run from north to south or from south to north
      bool northFirst = part.rows > 1 && coverage.y[0] > coverage.y[1];
      int wrong = 0;
      for (int time = 0; time < grid.times; time++) {
        for (int level = 0; level < grid.levels; level++) {
          for (int row = 0; row < part.rows; row++) {
            for (int column = 0; column < part.columns; column++) {
              float value = coverage.at(northFirst ? part.rows - 1 - row : row, column, time * grid.levels + level);
              if (value != cellValue(time, level, part.firstRow + row, part.firstColumn + column)) wrong++;
            }
          }
        }
      }
      LONGS_EQUAL(0, wrong);
    }
  }
}
