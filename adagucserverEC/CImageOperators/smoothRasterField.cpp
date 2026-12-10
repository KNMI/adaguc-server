#include "smoothRasterField.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <vector>
#include <GenericDataWarper/GDWDrawFunctionSettings.h>
#include "CCDFTypes.h"
#include "Types/CPointTypes.h"

// The smoothed grid is computed lazily in square tiles, so the work and memory scale with the part of the grid that is actually read.
static constexpr int SMOOTHING_TILE_SIZE = 64;

template <typename T> std::vector<double> smoothRasterRegion(const T *sourceGrid, int width, int height, i4box region, int r, int wrapWidth, bool hasNodataValue, double nodataValue) {
  int x0 = region.left;
  int y0 = region.bottom;
  int x1 = region.right;
  int y1 = region.top;
  int tileWidth = x1 - x0;
  int rowStart = std::max(0, y0 - r);
  int rowEnd = std::min(height, y1 + r);

  double nodataAsDouble = hasNodataValue ? (double)(T)nodataValue : 0.0;
  auto isValid = [&](double value) { return std::isfinite(value) && !(hasNodataValue && value == nodataAsDouble); };

  // Both passes keep a running sum: moving the window one cell adds the value that enters it and subtracts the value that
  // leaves it, so the cost per cell does not depend on the radius r.
  // Subtracting a value that is much larger than what remains (like an undeclared fill value of 1e37 leaving the window) loses
  // the precision of the remaining sum. In that case the window is summed again from scratch. Smooth fields never trigger it.
  auto lostPrecision = [](double removed, double remaining) { return !(std::abs(remaining) * (1 << 20) >= std::abs(removed)); };

  // Horizontal pass: sum and count of valid values within [x-r, x+r], for the tile's columns and r extra rows above and below.
  // On a grid that wraps in longitude the window wraps around; without wrapping it is clipped at the edges of the grid.
  auto sourceColumn = [&](int sx) { return wrapWidth > 0 && (sx < 0 || sx >= wrapWidth) ? (sx % wrapWidth + wrapWidth) % wrapWidth : sx; };
  // A window spanning the world uses each longitude once, so it is the same for every column.
  bool windowSpansWorld = wrapWidth > 0 && 2 * r + 1 >= wrapWidth;
  size_t numRowElements = (size_t)(rowEnd - rowStart) * tileWidth;
  std::vector<double> rowSum(numRowElements);
  std::vector<int32_t> rowCount(numRowElements);
  for (int y = rowStart; y < rowEnd; y++) {
    const T *sourceRow = sourceGrid + (size_t)y * width;
    size_t rowBase = (size_t)(y - rowStart) * tileWidth;
    double sum = 0;
    int32_t count = 0;
    auto add = [&](int sx) {
      double value = (double)sourceRow[sourceColumn(sx)];
      if (isValid(value)) {
        sum += value;
        count++;
      }
    };
    // Returns true when the remaining sum lost its precision.
    auto remove = [&](int sx) {
      double value = (double)sourceRow[sourceColumn(sx)];
      if (!isValid(value)) return false;
      sum -= value;
      count--;
      return lostPrecision(value, sum);
    };
    auto sumWindow = [&](int x) {
      sum = 0;
      count = 0;
      int a = wrapWidth > 0 ? x - r : std::max(0, x - r);
      int b = wrapWidth > 0 ? x + r : std::min(width - 1, x + r);
      for (int sx = a; sx <= b; sx++) add(sx);
    };
    if (windowSpansWorld) {
      for (int sx = 0; sx < wrapWidth; sx++) add(sx);
      std::fill_n(rowSum.begin() + rowBase, tileWidth, sum);
      std::fill_n(rowCount.begin() + rowBase, tileWidth, count);
      continue;
    }
    // The window of the first column, then slide it to the right.
    sumWindow(x0);
    for (int x = x0; x < x1; x++) {
      if (x > x0) {
        int leaving = x - 1 - r;
        int entering = x + r;
        if ((wrapWidth > 0 || leaving >= 0) && remove(leaving)) {
          sumWindow(x);
        } else if (wrapWidth > 0 || entering <= width - 1) {
          add(entering);
        }
      }
      rowSum[rowBase + (x - x0)] = sum;
      rowCount[rowBase + (x - x0)] = count;
    }
  }

  // Vertical pass: sum and count of the horizontal results within [y-r, y+r], clipped at the top and bottom of the grid, row by
  // row so memory is read in order.
  std::vector<double> result((size_t)(y1 - y0) * tileWidth);
  std::vector<double> columnSum(tileWidth, 0.0);
  std::vector<int32_t> columnCount(tileWidth, 0);
  auto rowIndex = [&](int sy, int i) { return (size_t)(sy - rowStart) * tileWidth + i; };
  auto sumColumnWindow = [&](int y, int i) {
    columnSum[i] = 0;
    columnCount[i] = 0;
    for (int sy = std::max(0, y - r); sy <= std::min(height - 1, y + r); sy++) {
      columnSum[i] += rowSum[rowIndex(sy, i)];
      columnCount[i] += rowCount[rowIndex(sy, i)];
    }
  };
  // The window of the first row, then slide it down.
  for (int i = 0; i < tileWidth; i++) sumColumnWindow(y0, i);
  for (int y = y0; y < y1; y++) {
    if (y > y0) {
      int leaving = y - 1 - r;
      int entering = y + r;
      for (int i = 0; i < tileWidth; i++) {
        if (leaving >= 0) {
          double value = rowSum[rowIndex(leaving, i)];
          columnSum[i] -= value;
          columnCount[i] -= rowCount[rowIndex(leaving, i)];
          if (lostPrecision(value, columnSum[i])) {
            sumColumnWindow(y, i);
            continue;
          }
        }
        if (entering <= height - 1) {
          columnSum[i] += rowSum[rowIndex(entering, i)];
          columnCount[i] += rowCount[rowIndex(entering, i)];
        }
      }
    }
    size_t tileBase = (size_t)(y - y0) * tileWidth;
    for (int i = 0; i < tileWidth; i++) {
      result[tileBase + i] = columnCount[i] > 0 ? columnSum[i] / columnCount[i] : NAN;
    }
  }
  return result;
}

// Callers only invoke this when settings.smoothingFiter > 0.
template <typename T> T smoothingAtLocation(int sourceX, int sourceY, T *sourceGrid, GDWState &warperState, GDWDrawFunctionSettings &settings) {
  int width = warperState.sourceGridWidth;
  int height = warperState.sourceGridHeight;
  if (sourceX < 0 || sourceY < 0 || sourceX >= width || sourceY >= height) return (T)settings.dfNodataValue;

  int tilesX = (width + SMOOTHING_TILE_SIZE - 1) / SMOOTHING_TILE_SIZE;
  int tilesY = (height + SMOOTHING_TILE_SIZE - 1) / SMOOTHING_TILE_SIZE;
  if (settings.smoothingMemo.empty()) {
    settings.smoothingMemo.resize((size_t)tilesX * tilesY);
  }

  int tileX = sourceX / SMOOTHING_TILE_SIZE;
  int tileY = sourceY / SMOOTHING_TILE_SIZE;
  auto &tile = settings.smoothingMemo[(size_t)tileY * tilesX + tileX];
  if (tile.empty()) {
    i4box region = {tileX * SMOOTHING_TILE_SIZE, tileY * SMOOTHING_TILE_SIZE, std::min(width, (tileX + 1) * SMOOTHING_TILE_SIZE), std::min(height, (tileY + 1) * SMOOTHING_TILE_SIZE)};
    tile = smoothRasterRegion<T>(sourceGrid, width, height, region, (int)settings.smoothingFiter, settings.smoothingWrapWidth, settings.hasNodataValue, settings.dfNodataValue);
  }

  int tileWidth = std::min(width, (tileX + 1) * SMOOTHING_TILE_SIZE) - tileX * SMOOTHING_TILE_SIZE;
  double value = tile[(size_t)(sourceY - tileY * SMOOTHING_TILE_SIZE) * tileWidth + (sourceX - tileX * SMOOTHING_TILE_SIZE)];
  return (T)(std::isnan(value) ? settings.dfNodataValue : value);
}

#define SPECIALIZE_TEMPLATE(CDFTYPE, CPPTYPE)                                                                                                                                                          \
  template CPPTYPE smoothingAtLocation<CPPTYPE>(int, int, CPPTYPE *, GDWState &, GDWDrawFunctionSettings &);                                                                                           \
  template std::vector<double> smoothRasterRegion<CPPTYPE>(const CPPTYPE *, int, int, i4box, int, int, bool, double);
ENUMERATE_OVER_CDFTYPES(SPECIALIZE_TEMPLATE)

#undef SPECIALIZE_TEMPLATE
