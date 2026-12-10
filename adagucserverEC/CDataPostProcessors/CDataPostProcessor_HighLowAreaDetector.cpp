#include "CDataPostProcessor_HighLowAreaDetector.h"
#include <CImageWarper.h>
#include <utils/GeometryUtils.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <CImageOperators/smoothRasterField.h>
#include <CDebugger.h>

/************************/
/*  CDPPHighLowAreaDetector  */
/************************/

/**Example:
 *
  <Style name="highlow_areas">
    <DataPostProc algorithm="highlowareadetector" select="air_pressure_at_sea_level" b="1013" c="1"/>
  </Style>

  Attributes:
    a: spacing between the starting points of the walks, in grid cells (default 10)
    b: average value; lows must lie below it and highs above it (default: the average of all lows and highs)
    c: distance from b that a low or high must reach to be shown (default: 1% of b)


  <Layer type="database">
    <Name>air_pressure_at_sea_level</Name>
    <Title>High/Low pressure areas</Title>
    <Variable>air_pressure_at_sea_level</Variable>
    <FilePath filter="">{ADAGUC_PATH}data/datasets/pressure-for-h-and-l-detection.nc</FilePath>
    <Dimension name="time" units="ISO8601" default="min">time</Dimension>
    <Styles>highlow_areas</Styles>
  </Layer>
 */

const char *CDPPHighLowAreaDetector::getId() { return CDATAPOSTPROCESSOR_HighLowAreaDetector_ID; }
int CDPPHighLowAreaDetector::isApplicable(CServerConfig::XMLE_DataPostProc *proc, CDataSource *, int) {
  if (proc->attr.algorithm == (CDATAPOSTPROCESSOR_HighLowAreaDetector_ID)) {
    return CDATAPOSTPROCESSOR_RUNAFTERREADING | CDATAPOSTPROCESSOR_RUNBEFOREREADING;
  }
  return CDATAPOSTPROCESSOR_NOTAPPLICABLE;
}

int CDPPHighLowAreaDetector::execute(CServerConfig::XMLE_DataPostProc *proc, CDataSource *dataSource, int mode, double *, size_t) {
  if (isApplicable(proc, dataSource, mode) == false) {
    return -1;
  }
  CDBError("Not implemented yet");
  return 1;
}

constexpr int smoothingRadius = 16;
// Lows and highs are found on the strongly smoothed field, then placed on a lightly smoothed one, where the map shows them.
constexpr int placementSmoothingRadius = 4;
constexpr int clusterRadius = 48;

// Check the center first so equal values do not cause a move.
const std::array<i4point, 9> searchWindow = {
    {{.x = 0, .y = 0}, {.x = -1, .y = 1}, {.x = 0, .y = 1}, {.x = 1, .y = 1}, {.x = 1, .y = 0}, {.x = 1, .y = -1}, {.x = 0, .y = -1}, {.x = -1, .y = -1}, {.x = -1, .y = 0}}};

/** Find a cell index. Only connected longitude edges wrap; other outside cells give -1. */
int getGridPointer(int x, int y, int w, int h, int wrapWidth) {
  if (y < 0 || y >= h) return -1;
  if (wrapWidth > 0) {
    x = (x % wrapWidth + wrapWidth) % wrapWidth;
  } else if (x < 0 || x >= w) {
    return -1;
  }
  return x + y * w;
}

/** Convert a cell center to screen pixels and latitude/longitude. */
PointDVWithLatLon projectGridPointToScreen(i4point p, CDataSource *dataSource, CImageWarper &warper, float pointValue) {
  f8point model = {.x = dataSource->dfCellSizeX * p.x + dataSource->dfBBOX[0] + dataSource->dfCellSizeX / 2, .y = dataSource->dfCellSizeY * p.y + dataSource->dfBBOX[3] + dataSource->dfCellSizeY / 2};

  // Go through latitude/longitude to reach the requested map projection.
  f8point lalo = model;
  warper.reprojModelToLatLon(lalo);

  auto pointsInScreen = lalo;
  warper.reprojfromLatLon(pointsInScreen);

  // Convert map coordinates to pixels.
  std::vector<f8point> pointsInPixel = {pointsInScreen};
  getPixelCoordinateListFromGetMapCoordinateListInPlace(pointsInPixel, (*dataSource));

  int px = pointsInPixel[0].x;
  int py = pointsInPixel[0].y;
  double lon = lalo.x;
  double lat = lalo.y;

  return PointDVWithLatLon(px, py, lon, lat, pointValue);
}

struct PointCluster {
  i4point location;
  double value;
};

/** Keep the strongest point in each nearby group. */
std::vector<PointCluster> clusterPoints(const std::vector<i4point> &walkedPoints, const std::vector<double> &data, int w, int h, int wrapWidth, int clusterRadius, bool preferLower,
                                        bool doClustering = true) {
  std::vector<PointCluster> candidates;
  for (const auto &p: walkedPoints) {
    double value = data[getGridPointer(p.x, p.y, w, h, wrapWidth)];
    if (std::isfinite(value)) candidates.push_back({.location = p, .value = value});
  }
  if (!doClustering) {
    return candidates;
  }

  // Check stronger points first; use position to break ties.
  std::ranges::sort(candidates, [preferLower](const PointCluster &a, const PointCluster &b) {
    if (a.value != b.value) return preferLower ? a.value < b.value : a.value > b.value;
    if (a.location.y != b.location.y) return a.location.y < b.location.y;
    return a.location.x < b.location.x;
  });

  // Store kept points in small areas to make nearby checks quick.
  const int bucketSize = clusterRadius + 1;
  auto bucketCoordinate = [bucketSize](int coordinate) { return coordinate / bucketSize - (coordinate % bucketSize < 0); };
  std::map<std::pair<int, int>, std::vector<i4point>> buckets;
  std::vector<PointCluster> pointClusters;
  for (const auto &candidate: candidates) {
    const auto &p = candidate.location;
    int bx = bucketCoordinate(p.x);
    int by = bucketCoordinate(p.y);
    // Only this area and its eight neighbors can contain a close point.
    auto hasNearbyPoint = [&](int candidateX) {
      int candidateBucket = bucketCoordinate(candidateX);
      for (int y = by - 1; y <= by + 1; y++) {
        for (int x = candidateBucket - 1; x <= candidateBucket + 1; x++) {
          auto bucket = buckets.find({x, y});
          if (bucket == buckets.end()) continue;
          if (std::ranges::any_of(bucket->second, [&](const i4point &accepted) { return std::abs(candidateX - accepted.x) <= clusterRadius && std::abs(p.y - accepted.y) <= clusterRadius; }))
            return true;
        }
      }
      return false;
    };
    bool nearby = hasNearbyPoint(p.x);
    // Also check across the longitude seam on global grids.
    if (wrapWidth > 0 && !nearby) nearby = hasNearbyPoint(p.x - wrapWidth) || hasNearbyPoint(p.x + wrapWidth);
    if (!nearby) {
      pointClusters.push_back(candidate);
      buckets[{bx, by}].push_back(p);
    }
  }
  return pointClusters;
}

/** Place starting points at regular grid intervals. */
std::vector<i4point> createGridSeeds(int w, int h, int stride) {
  std::vector<i4point> seeds;
  // TODO: Restrict seeds to the requested map extent.
  for (int y = 0; y < h; y += stride) {
    for (int x = 0; x < w; x += stride) {
      seeds.push_back({.x = x, .y = y});
    }
  }
  return seeds;
}

/** Move point to its lowest (or highest) neighbor.
 * Returns false when it cannot move: no neighbor is lower (or higher), or the cell has no data.
 */
bool stepToBetterNeighbor(i4point &point, const std::vector<double> &data, int w, int h, int wrapWidth, bool preferLower) {
  std::array<double, 9> values;
  std::array<int, 9> indices;
  for (size_t j = 0; j < searchWindow.size(); j++) {
    indices[j] = getGridPointer(point.x + searchWindow[j].x, point.y + searchWindow[j].y, w, h, wrapWidth);
    // Outside neighbors cannot win the search.
    values[j] = indices[j] < 0 ? (preferLower ? INFINITY : -INFINITY) : data[indices[j]];
  }
  // A cell without data has no direction to walk in; clusterPoints drops it.
  if (!std::isfinite(values[0])) return false;
  auto best = preferLower ? std::ranges::min_element(values) : std::ranges::max_element(values);
  size_t bestIndex = std::distance(values.begin(), best);
  // The center comes first in searchWindow, so a neighbor only wins when it is strictly better.
  if (bestIndex == 0) return false;
  point.x = indices[bestIndex] % w;
  point.y = indices[bestIndex] / w;
  return true;
}

/** Walk every point in place to a low spot (preferLower) or a high spot: a point keeps moving while it can, and stops
 * where no neighbor is lower (or higher). Every step goes to a strictly lower (or higher) value, so every walk ends.
 */
void walkToExtrema(std::vector<i4point> &points, const std::vector<double> &data, int w, int h, int wrapWidth, bool preferLower) {
  for (auto &point: points) {
    // Keep positions inside the grid, including grids with a repeated last longitude.
    int start = getGridPointer(point.x, point.y, w, h, wrapWidth);
    if (start < 0) continue;
    point = {.x = start % w, .y = start / w};
    while (stepToBetterNeighbor(point, data, w, h, wrapWidth, preferLower)) {
    }
  }
}

/** True for a cell in the outer row or column of the grid. A walk that stops there walked off the grid: the low or high
 * lies beyond it. On a grid that wraps around the world in longitude only the first and last rows are edges.
 */
bool isOnGridEdge(const i4point &point, int w, int h, int wrapWidth) {
  if (point.y == 0 || point.y == h - 1) return true;
  return wrapWidth == 0 && (point.x == 0 || point.x == w - 1);
}

/** Removes the walked points that ended on the edge of the grid, in one pass, see isOnGridEdge. */
void removePointsOnGridEdge(std::vector<i4point> &points, int w, int h, int wrapWidth) {
  std::erase_if(points, [&](const i4point &point) { return isOnGridEdge(point, w, h, wrapWidth); });
}

/** Keeps only the lows at least skipDistance below average and the highs at least skipDistance above it. Without an average, the average of all lows and highs together is used; without a
 * skipDistance, 1% of the average.
 */
void removeClustersNearAverage(std::vector<PointCluster> &lowClusters, std::vector<PointCluster> &highClusters, std::optional<double> average = std::nullopt,
                               std::optional<double> skipDistance = std::nullopt) {
  if (!average.has_value()) {
    size_t count = lowClusters.size() + highClusters.size();
    if (count == 0) return;
    auto addValue = [](double sum, const PointCluster &cluster) { return sum + cluster.value; };
    double sum = std::accumulate(lowClusters.begin(), lowClusters.end(), 0.0, addValue);
    sum = std::accumulate(highClusters.begin(), highClusters.end(), sum, addValue);
    average = sum / count;
  }
  double distance = skipDistance.value_or(std::abs(*average) * 0.01);
  // A low must lie at least distance below the average and a high at least distance above it. This drops the lows above
  // the average and the highs below it too: weak dips inside a high and weak bumps inside a low.
  std::erase_if(lowClusters, [&](const PointCluster &cluster) { return cluster.value > *average - distance; });
  std::erase_if(highClusters, [&](const PointCluster &cluster) { return cluster.value < *average + distance; });
}

/** Moves each low (preferLower) or high to the lowest or highest spot it walks to on placementData. The strong smoothing
 * that finds the lows and highs also pulls them towards the broad side of an uneven low or high, so they are placed on a
 * lightly smoothed field. A walk that ends on the edge of the grid keeps the found location.
 */
void placeClusters(std::vector<PointCluster> &clusters, const std::vector<double> &placementData, int w, int h, int wrapWidth, bool preferLower) {
  for (auto &cluster: clusters) {
    i4point point = cluster.location;
    while (stepToBetterNeighbor(point, placementData, w, h, wrapWidth, preferLower)) {
    }
    if (isOnGridEdge(point, w, h, wrapWidth)) continue;
    cluster.location = point;
    cluster.value = placementData[getGridPointer(point.x, point.y, w, h, wrapWidth)];
  }
}

/** Add each kept point to the map using its style value. */
void appendClusterPoints(const std::vector<PointCluster> &clusters, DataObject *destination, CDataSource *dataSource, CImageWarper &warper, float category) {
  for (const auto &cluster: clusters) {
    destination->points.push_back(projectGridPointToScreen(cluster.location, dataSource, warper, category));
  }
}

int CDPPHighLowAreaDetector::execute(CServerConfig::XMLE_DataPostProc *proc, CDataSource *dataSource, int mode) {
  if (isApplicable(proc, dataSource, mode) == false) {
    return -1;
  }
  if (mode != CDATAPOSTPROCESSOR_RUNAFTERREADING) {
    return 0;
  }

  CDBDebug(CDATAPOSTPROCESSOR_HighLowAreaDetector_ID);

  CImageWarper warper;
  if (dataSource->srvParams->geoParams.crs.empty()) {
    dataSource->srvParams->geoParams.crs = "EPSG:4236";
  }
  warper.initreproj(dataSource, dataSource->srvParams->geoParams, &dataSource->srvParams->cfg->Projection);

  // Attribute 'a' sets the spacing between starting points, in grid cells.
  int stride = 10;
  if (!proc->attr.a.empty()) {
    auto value = atof(proc->attr.a.c_str());
    if (value < 1) value = 1;
    stride = value;
  }
  // Attribute 'b' sets the average and 'c' the distance from it that a low or high must reach to be shown, see
  // removeClustersNearAverage. Without them the average of all lows and highs is used, and 1% of that average.
  std::optional<double> skipAverage;
  std::optional<double> skipDistance;
  if (!proc->attr.b.empty()) skipAverage = atof(proc->attr.b.c_str());
  if (!proc->attr.c.empty()) skipDistance = atof(proc->attr.c.c_str());
  const int wrapWidth = getLongitudeWrapWidth(*dataSource);
  auto gridIndexPoint = createGridSeeds((int)dataSource->dWidth, (int)dataSource->dHeight, stride);

  int id = 0; // TODO check if not grows besided number of available objects
  const auto selectItems = CT::split(proc->attr.select, ",");
  for (auto &con: selectItems) {
    auto ob = dataSource->getDataObjectByName(con.c_str());
    if (ob == nullptr) {
      CDBWarning("Cannot select variable %s in datapostproc PointsFromGrid, skipping point rendering", con.c_str());
      continue;
    }
    if (ob->cdfVariable == NULL) {
      CDBError("Dataobject %s has no variable", con.c_str());
      throw __LINE__;
    }

    auto destob = dataSource->getDataObject(id);
    if (ob->cdfVariable->getType() != CDF_FLOAT) {
      CDBError("Can only work with CDF_FLOAT");
      throw __LINE__;
    }
    float *orgVardata = (float *)ob->cdfVariable->data;

    const int w = (int)dataSource->dWidth;
    const int h = (int)dataSource->dHeight;
    // Smooth the field before looking for highs and lows.
    auto data = smoothRasterRegion<float>(orgVardata, w, h, {0, 0, w, h}, smoothingRadius, wrapWidth, ob->hasNodataValue, ob->hasNodataValue ? ob->dfNodataValue : NAN);
    // Copies of the seeds, each walked in place to its low or high spot.
    std::vector<i4point> gridIndicesLow = gridIndexPoint;
    std::vector<i4point> gridIndicesHigh = gridIndexPoint;
    walkToExtrema(gridIndicesLow, data, w, h, wrapWidth, true);
    walkToExtrema(gridIndicesHigh, data, w, h, wrapWidth, false);
    // Walks that ended on the edge of the grid are gone: they have no high or low inside the grid.
    removePointsOnGridEdge(gridIndicesLow, w, h, wrapWidth);
    removePointsOnGridEdge(gridIndicesHigh, w, h, wrapWidth);
    // Several walks may reach the same high or low; keep nearby results together.
    auto lowClusters = clusterPoints(gridIndicesLow, data, w, h, wrapWidth, clusterRadius, true, true);
    auto highClusters = clusterPoints(gridIndicesHigh, data, w, h, wrapWidth, clusterRadius, false, true);
    // Lows and highs close to the average pressure are weak; leave them out.
    removeClustersNearAverage(lowClusters, highClusters, skipAverage, skipDistance);
    // Place the remaining lows and highs where the map shows them.
    if (!lowClusters.empty() || !highClusters.empty()) {
      auto placementData = smoothRasterRegion<float>(orgVardata, w, h, {0, 0, w, h}, placementSmoothingRadius, wrapWidth, ob->hasNodataValue, ob->hasNodataValue ? ob->dfNodataValue : NAN);
      placeClusters(lowClusters, placementData, w, h, wrapWidth, true);
      placeClusters(highClusters, placementData, w, h, wrapWidth, false);
    }
    CDBDebug("Found %lu low clusters and %lu high clusters", lowClusters.size(), highClusters.size());

    // Styles use category 0 for lows and 2 for highs.
    appendClusterPoints(lowClusters, destob, dataSource, warper, 0);
    appendClusterPoints(highClusters, destob, dataSource, warper, 2);
    id++;
  }

  return 0;
}
