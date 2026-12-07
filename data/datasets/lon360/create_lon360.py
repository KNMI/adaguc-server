"""
Writes the test file for requests on a grid in longitude and latitude that runs from 0 to 360 degrees, as many global
models have: 72 x 36 cells of 5 degrees, with longitudes 2.5 to 357.5. adaguc-server puts such a grid in the order of
-180 to 180 after it is read.

Every cell holds the number of its cell in the file, row * 1000 + column (row 0 is the most southern, column 0 is at
longitude 2.5), so a returned value tells exactly which cell it came from.

Usage (writes next to this script): python3 create_lon360.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

COLUMNS, ROWS, CELLSIZE = 72, 36, 5.0


def write(name: str):
    with netCDF4.Dataset(os.path.join(HERE, name), "w") as target:
        target.createDimension("lon", COLUMNS)
        target.createDimension("lat", ROWS)
        target.createDimension("time", 1)
        lon = target.createVariable("lon", "f8", ("lon",))
        lon.standard_name = "longitude"
        lon.units = "degrees_east"
        lon[:] = (np.arange(COLUMNS) + 0.5) * CELLSIZE
        lat = target.createVariable("lat", "f8", ("lat",))
        lat.standard_name = "latitude"
        lat.units = "degrees_north"
        lat[:] = -90 + (np.arange(ROWS) + 0.5) * CELLSIZE
        time = target.createVariable("time", "f8", ("time",))
        time.units = "hours since 2026-01-01 00:00:00"
        time.standard_name = "time"
        time[:] = [0]
        cell = target.createVariable("cell", "f4", ("time", "lat", "lon"))
        cell.long_name = "row * 1000 + column of the cell in the file"
        cell.units = "1"
        rows, columns = np.meshgrid(np.arange(ROWS), np.arange(COLUMNS), indexing="ij")
        cell[0] = (rows * 1000 + columns).astype("f4")


if __name__ == "__main__":
    write("lon360_cells.nc")
