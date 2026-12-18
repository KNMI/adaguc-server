#include <algorithm>
#include <cmath>
#include <vector>
#include <Types/GeoParameters.h>
#include <CImageWarper.h>
#include "CDebugger.h"
#include "utils/projectionUtils.h"

static const bool GenericDataWarper_DEBUG = false;

static const int SAMPLE_INTERVALS = 32; // The destination grid is sampled at this many intervals in x and y
static const int MARGIN_CELLS = 2;      // Cells added at each side of the extent

/**
 * Finds the part of the source grid that a destination grid needs: [first column, first row, column after the last, row after the
 * last]. It is empty when the destination grid lies next to the source grid, and -1,-1,-1,-1 when no position of the destination
 * grid has a place in the projection of the source grid.
 *
 * A sample of positions of the destination grid is projected to the source grid, which divides it in patches. The extent is the box
 * around the patches that touch the source grid, each enlarged by how much it bends between the positions. It is the whole grid when
 * a position has no place in the projection of the source grid.
 */
int gdwFindPixelExtent(int *PXExtentBasedOnSource, GeoParameters &sourceGeoParams, GeoParameters &destGeoParams, CImageWarper *warper) {
  const int sourceWidth = sourceGeoParams.width;
  const int sourceHeight = sourceGeoParams.height;

  auto setExtent = [PXExtentBasedOnSource](int firstColumn, int firstRow, int columnAfterLast, int rowAfterLast) {
    PXExtentBasedOnSource[0] = firstColumn;
    PXExtentBasedOnSource[1] = firstRow;
    PXExtentBasedOnSource[2] = columnAfterLast;
    PXExtentBasedOnSource[3] = rowAfterLast;
    if (GenericDataWarper_DEBUG) {
      CDBDebug("PXExtentBasedOnSource = [%d,%d,%d,%d]", firstColumn, firstRow, columnAfterLast, rowAfterLast);
    }
    return 0;
  };

  const double sourceOriginX = sourceGeoParams.bbox.left;
  const double sourceOriginY = sourceGeoParams.bbox.top;
  const double sourceSpanX = sourceGeoParams.bbox.right - sourceGeoParams.bbox.left;
  const double sourceSpanY = sourceGeoParams.bbox.bottom - sourceGeoParams.bbox.top;
  if (sourceWidth <= 0 || sourceHeight <= 0 || destGeoParams.width <= 0 || destGeoParams.height <= 0 || sourceSpanX == 0 || sourceSpanY == 0) {
    return setExtent(-1, -1, -1, -1);
  }

  // Positions spread over the bbox of the destination grid. At least two intervals, also for one pixel: the bend is known at the
  // positions between two others only, and it is what tells that the date line of a grid of the world lies between two positions.
  const int intervalsX = std::clamp(destGeoParams.width, 2, SAMPLE_INTERVALS);
  const int intervalsY = std::clamp(destGeoParams.height, 2, SAMPLE_INTERVALS);
  const int columns = intervalsX + 1, rows = intervalsY + 1;
  const size_t count = size_t(columns) * rows;
  std::vector<double> x(count), y(count);
  for (int j = 0; j < rows; j++) {
    for (int i = 0; i < columns; i++) {
      x[size_t(j) * columns + i] = destGeoParams.bbox.left + (destGeoParams.bbox.right - destGeoParams.bbox.left) * i / intervalsX;
      y[size_t(j) * columns + i] = destGeoParams.bbox.top + (destGeoParams.bbox.bottom - destGeoParams.bbox.top) * j / intervalsY;
    }
  }

  // To the projection of the source grid: a position without a place there is not finite afterwards
  if (warper->isProjectionRequired()) {
    proj_trans_generic(warper->projSourceToDest, PJ_INV, x.data(), sizeof(double), count, y.data(), sizeof(double), count, nullptr, 0, 0, nullptr, 0, 0);
  }

  // To columns and rows of the source grid, as doubles: a position can be too far away for an integer
  size_t found = 0;
  for (size_t p = 0; p < count; p++) {
    if (!std::isfinite(x[p]) || !std::isfinite(y[p])) continue;
    x[p] = (x[p] - sourceOriginX) / sourceSpanX * sourceWidth;
    y[p] = (y[p] - sourceOriginY) / sourceSpanY * sourceHeight;
    found++;
  }
  if (found == 0) {
    return setExtent(-1, -1, -1, -1);
  }
  if (found < count) {
    // Next to a position without a place the source grid can be used up to its edge
    return setExtent(0, 0, sourceWidth, sourceHeight);
  }

  // How much the columns and rows bend at each position: the difference with a straight line through the positions next to it
  std::vector<double> bendX(count, 0.0), bendY(count, 0.0);
  auto bend = [&x, &y, &bendX, &bendY](size_t before, size_t middle, size_t after) {
    bendX[middle] = std::max(bendX[middle], std::fabs(x[before] - 2 * x[middle] + x[after]));
    bendY[middle] = std::max(bendY[middle], std::fabs(y[before] - 2 * y[middle] + y[after]));
  };
  for (int j = 0; j < rows; j++) {
    for (int i = 1; i < columns - 1; i++) {
      size_t p = size_t(j) * columns + i;
      bend(p - 1, p, p + 1);
    }
  }
  for (int j = 1; j < rows - 1; j++) {
    for (int i = 0; i < columns; i++) {
      size_t p = size_t(j) * columns + i;
      bend(p - columns, p, p + columns);
    }
  }

  // A source grid in longitude and latitude beyond 180 degrees, like 0 to 360: longitudes are found between -180 and 180
  bool wholeWidth = isLonLatProjection(sourceGeoParams.crs) && (std::max(sourceGeoParams.bbox.left, sourceGeoParams.bbox.right) > 180.0 + 1e-9 ||
                                                                 std::min(sourceGeoParams.bbox.left, sourceGeoParams.bbox.right) < -180.0 - 1e-9);

  // The box around the patches that touch the source grid, each enlarged by its bend and the margin
  const double noBend = 1e-3;
  bool touches = false;
  double minX = 0, maxX = 0, minY = 0, maxY = 0;
  for (int j = 0; j < rows - 1; j++) {
    for (int i = 0; i < columns - 1; i++) {
      const size_t corners[4] = {size_t(j) * columns + i, size_t(j) * columns + i + 1, size_t(j + 1) * columns + i, size_t(j + 1) * columns + i + 1};
      double patchMinX = x[corners[0]], patchMaxX = x[corners[0]], patchMinY = y[corners[0]], patchMaxY = y[corners[0]];
      double patchBendX = 0, patchBendY = 0;
      for (size_t corner : corners) {
        patchMinX = std::min(patchMinX, x[corner]);
        patchMaxX = std::max(patchMaxX, x[corner]);
        patchMinY = std::min(patchMinY, y[corner]);
        patchMaxY = std::max(patchMaxY, y[corner]);
        patchBendX = std::max(patchBendX, bendX[corner]);
        patchBendY = std::max(patchBendY, bendY[corner]);
      }
      const double marginX = MARGIN_CELLS + (patchBendX > noBend ? std::ceil(patchBendX) : 0);
      const double marginY = MARGIN_CELLS + (patchBendY > noBend ? std::ceil(patchBendY) : 0);
      patchMinX = std::floor(patchMinX) - marginX;
      patchMaxX = std::floor(patchMaxX) + 1 + marginX;
      patchMinY = std::floor(patchMinY) - marginY;
      patchMaxY = std::floor(patchMaxY) + 1 + marginY;
      bool touchesColumns = wholeWidth || (patchMaxX > 0 && patchMinX < sourceWidth);
      if (!touchesColumns || patchMaxY <= 0 || patchMinY >= sourceHeight) continue;
      if (!touches) {
        minX = patchMinX;
        maxX = patchMaxX;
        minY = patchMinY;
        maxY = patchMaxY;
        touches = true;
      }
      minX = std::min(minX, patchMinX);
      maxX = std::max(maxX, patchMaxX);
      minY = std::min(minY, patchMinY);
      maxY = std::max(maxY, patchMaxY);
    }
  }
  if (!touches) {
    return setExtent(0, 0, 0, 0);
  }

  auto within = [](double value, int size) { return int(std::min(std::max(value, 0.0), double(size))); };
  int firstColumn = within(minX, sourceWidth), columnAfterLast = within(maxX, sourceWidth);
  int firstRow = within(minY, sourceHeight), rowAfterLast = within(maxY, sourceHeight);
  if (wholeWidth) {
    firstColumn = 0;
    columnAfterLast = sourceWidth;
  }
  return setExtent(firstColumn, firstRow, columnAfterLast, rowAfterLast);
}
