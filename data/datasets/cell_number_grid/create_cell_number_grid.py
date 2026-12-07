"""
Writes cell_number_grid_<orientation>.nc: a lat/lon grid of 60 x 60 cells of 0.1 degree, from 0 to 6 degrees. Every cell
holds row * 1000 + column (row 0 is the most southern, column 0 the most western), whatever the order in which x and y
are stored. One file for each order of x and y: xasc_yasc, xasc_ydesc, xdesc_yasc and xdesc_ydesc.

Used by the WCS sampling tests in tests/AdagucTests/TestWCS.py.

Usage (writes next to this script): python3 create_cell_number_grid.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

CELLS = 60
CELLSIZE = 0.1


def write(name: str, x_ascending: bool, y_ascending: bool):
    centres = (np.arange(CELLS) + 0.5) * CELLSIZE
    x, y = centres, centres
    rows, columns = np.meshgrid(np.arange(CELLS), np.arange(CELLS), indexing="ij")
    cells = (rows * 1000 + columns).astype("f4")
    if not x_ascending:
        x, cells = x[::-1], cells[:, ::-1]
    if not y_ascending:
        y, cells = y[::-1], cells[::-1, :]
    with netCDF4.Dataset(os.path.join(HERE, name), "w") as dataset:
        dataset.createDimension("lon", len(x))
        dataset.createDimension("lat", len(y))
        dataset.createDimension("time", 1)
        lon = dataset.createVariable("lon", "f8", ("lon",))
        lon.standard_name = "longitude"
        lon.units = "degrees_east"
        lon[:] = x
        lat = dataset.createVariable("lat", "f8", ("lat",))
        lat.standard_name = "latitude"
        lat.units = "degrees_north"
        lat[:] = y
        time = dataset.createVariable("time", "f8", ("time",))
        time.standard_name = "time"
        time.units = "seconds since 2020-01-01 00:00:00"
        time[:] = [0]
        cell = dataset.createVariable("cell", "f4", ("time", "lat", "lon"))
        cell.long_name = "row * 1000 + column of the cell in the grid"
        cell.units = "1"
        cell[0] = cells


if __name__ == "__main__":
    for x_order in ("asc", "desc"):
        for y_order in ("asc", "desc"):
            write(f"cell_number_grid_x{x_order}_y{y_order}.nc", x_order == "asc", y_order == "asc")
