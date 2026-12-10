"""
Writes the test file for the EDR cube examples of doc/tutorials/Configure_EDR_service.md: the default EPSG:4326 grid,
crs=native, resolution-x/resolution-y (number of positions) and resolution_x/resolution_y (cell size).

It is the grid of the figures in that document: a rotated pole grid of 20 x 14 cells of 0.1 rotated degrees, from -1.0
to 1.0 in x and from -0.7 to 0.7 in y, with its centre at 5 degrees east, 52 degrees north. Every cell holds the number
of its cell, row * 100 + column (row 0 is the most southern, column 0 the most western), so a returned value tells
exactly which cell it came from.

Usage (writes next to this script): python3 create_cube_resolution.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

COLUMNS, ROWS, CELLSIZE = 20, 14, 0.1
LEFT, BOTTOM = -1.0, -0.7  # outer edges of the grid in rotated degrees
CENTRE_LONGITUDE, CENTRE_LATITUDE = 5.0, 52.0


def write(name: str):
    with netCDF4.Dataset(os.path.join(HERE, name), "w") as target:
        target.createDimension("x", COLUMNS)
        target.createDimension("y", ROWS)
        target.createDimension("time", 1)
        # Cell centres, rounded so that they are the same doubles as a client calculates
        coordinates = {
            "x": np.round(LEFT + (np.arange(COLUMNS) + 0.5) * CELLSIZE, 10),
            "y": np.round(BOTTOM + (np.arange(ROWS) + 0.5) * CELLSIZE, 10),
        }
        for axis, values in coordinates.items():
            variable = target.createVariable(axis, "f8", (axis,))
            variable.standard_name = f"projection_{axis}_coordinate"
            variable[:] = values
        time = target.createVariable("time", "f8", ("time",))
        time.units = "hours since 2026-01-01 00:00:00"
        time.standard_name = "time"
        time[:] = [0]
        crs = target.createVariable("crs", "S1")
        crs.grid_mapping_name = "rotated_latitude_longitude"
        crs.grid_north_pole_latitude = np.float32(90 - CENTRE_LATITUDE)
        crs.grid_north_pole_longitude = np.float32(CENTRE_LONGITUDE - 180)
        cell = target.createVariable("cell", "f4", ("time", "y", "x"))
        cell.long_name = "row * 100 + column of the cell in the grid"
        cell.units = "1"
        cell.grid_mapping = "crs"
        rows, columns = np.meshgrid(np.arange(ROWS), np.arange(COLUMNS), indexing="ij")
        cell[0] = (rows * 100 + columns).astype("f4")


if __name__ == "__main__":
    write("cube_resolution.nc")
