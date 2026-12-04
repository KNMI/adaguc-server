"""
Writes contour_plateau.nc: air pressure on a rotated pole grid with a flat part of exactly 237.0 hPa, which is a contour
level, going down to 233.0 hPa in the south east corner. As 32 bit floats (pressure) and packed 16 bit integers
(pressure_packed).

Usage (writes next to this script): python3 create_contour_plateau.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

COLUMNS, ROWS, CELLSIZE = 60, 40, 0.5
CENTRE_LONGITUDE, CENTRE_LATITUDE = -25.0, 66.0
PLATEAU = 237.0


def write(name: str):
    with netCDF4.Dataset(os.path.join(HERE, name), "w") as target:
        target.createDimension("x", COLUMNS)
        target.createDimension("y", ROWS)
        target.createDimension("time", 1)
        coordinates = {
            "x": np.round((np.arange(COLUMNS) + 0.5 - COLUMNS / 2) * CELLSIZE, 10),
            "y": np.round((np.arange(ROWS) + 0.5 - ROWS / 2) * CELLSIZE, 10),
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

        # In tenths of hPa: 2370 on the plateau, and down to 2330 in the south east corner
        rows, columns = np.meshgrid(np.arange(ROWS), np.arange(COLUMNS), indexing="ij")
        to_corner = np.hypot((COLUMNS - 1 - columns) / COLUMNS, rows / ROWS)
        tenths = np.round(PLATEAU * 10 - 40 * np.clip(1 - to_corner / 0.6, 0, 1)).astype("i2")

        pressure = target.createVariable("pressure", "f4", ("time", "y", "x"))
        pressure.units = "hPa"
        pressure.standard_name = "air_pressure"
        pressure.grid_mapping = "crs"
        pressure[0] = (tenths / 10).astype("f4")

        packed = target.createVariable("pressure_packed", "i2", ("time", "y", "x"))
        packed.set_auto_maskandscale(False)
        packed.units = "hPa"
        packed.standard_name = "air_pressure"
        packed.grid_mapping = "crs"
        packed.scale_factor = 0.1
        packed[0] = tenths


if __name__ == "__main__":
    write("contour_plateau.nc")
