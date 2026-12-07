"""
Writes the test files for EDR on tiled satellite imagery, see adaguc.tests.tiled_geos.xml.

Three time steps of a grid of 200 x 200 cells in the geostationary projection of a satellite at 0 degrees east, like
Meteosat. The x and y coordinates are scanning angles in radians. The grid covers France and the western Mediterranean:
4 degrees west to 4 degrees east, 38 to 47 degrees north. Every cell holds time step * 1000000 + row * 1000 + column
(row 0 is the most northern, column 0 the most western), so a returned value tells exactly which cell of which file it
came from.

Usage (writes next to this script): python3 create_tiled_geos.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

COLUMNS, ROWS, CELLSIZE = 200, 200, 8.4e-05
LEFT, TOP = -0.0084, 0.1222  # outer edges of the grid in radians
TIMES = ["202601011200", "202601011210", "202601011220"]


def write(timestep: int):
    with netCDF4.Dataset(os.path.join(HERE, f"tiled_geos_{TIMES[timestep]}.nc"), "w") as target:
        target.createDimension("time", 1)
        target.createDimension("y", ROWS)
        target.createDimension("x", COLUMNS)
        x = target.createVariable("x", "f8", ("x",))
        x.standard_name = "projection_x_angular_coordinate"
        x.units = "radian"
        x[:] = LEFT + (np.arange(COLUMNS) + 0.5) * CELLSIZE
        y = target.createVariable("y", "f8", ("y",))
        y.standard_name = "projection_y_angular_coordinate"
        y.units = "radian"
        y[:] = TOP - (np.arange(ROWS) + 0.5) * CELLSIZE
        time = target.createVariable("time", "f8", ("time",))
        time.units = "minutes since 2026-01-01 12:00:00"
        time.standard_name = "time"
        time[:] = [timestep * 10]
        # The earth as seen by the satellite, scaled to a satellite height of 1: the coordinates are angles in radians
        projection = target.createVariable("projection", "i4")
        projection.grid_mapping_name = "geostationary"
        projection.proj4 = "+proj=geos +a=0.17823063258248095 +b=0.17763305861870649 +lon_0=0.0 +h=1.0 +sweep=y"
        projection.longitude_of_projection_origin = 0.0
        projection.latitude_of_projection_origin = 0.0
        projection.semi_major_axis = 6378137.0
        projection.semi_minor_axis = 6356752.3
        projection.perspective_point_height = 35785863.0
        projection.sweep_angle_axis = "y"
        cell = target.createVariable("cell", "f4", ("time", "y", "x"), zlib=True)
        cell.long_name = "time step * 1000000 + row * 1000 + column of the cell in the grid"
        cell.units = "1"
        cell.grid_mapping = "projection"
        rows, columns = np.meshgrid(np.arange(ROWS), np.arange(COLUMNS), indexing="ij")
        cell[0] = (timestep * 1000000 + rows * 1000 + columns).astype("f4")


if __name__ == "__main__":
    for step in range(len(TIMES)):
        write(step)
