"""
Writes polar_stereographic_longitude.nc: a north polar stereographic grid of 100 x 100 cells of 60 km, with the pole in
the middle. Every cell holds its own longitude, from 0 to 360 degrees. With lon_0 at 30 degrees west the dateline crosses
the rows of the grid at an angle, through two cells next to each other in most rows.

Used by the dateline tests in tests/AdagucTests/TestWCS.py and tests/AdagucTests/TestGenericImageWarper.py.

Usage (writes next to this script): python3 create_polar_stereographic_longitude.py
"""

import os

import netCDF4
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

LON_0 = -30


def write(name: str):
    edges = np.linspace(-3.0e6, 3.0e6, 101)
    centres = (edges[:-1] + edges[1:]) / 2
    x, y = np.meshgrid(centres, centres)
    with netCDF4.Dataset(os.path.join(HERE, name), "w") as dataset:
        dataset.createDimension("x", len(centres))
        dataset.createDimension("y", len(centres))
        dataset.createDimension("time", 1)
        for axis_name in ("x", "y"):
            axis = dataset.createVariable(axis_name, "f8", (axis_name,))
            axis.standard_name = f"projection_{axis_name}_coordinate"
            axis.units = "m"
            axis[:] = centres
        time = dataset.createVariable("time", "f8", ("time",))
        time.standard_name = "time"
        time.units = "seconds since 2020-01-01 00:00:00"
        time[:] = [0]
        projection = dataset.createVariable("projection", "i4")
        projection.grid_mapping_name = "polar_stereographic"
        projection.proj4_params = f"+proj=stere +lat_0=90 +lon_0={LON_0} +lat_ts=60 +a=6378137 +b=6356752 +units=m +no_defs"
        longitude = dataset.createVariable("longitude", "f4", ("time", "y", "x"))
        longitude.grid_mapping = "projection"
        longitude.units = "degrees"
        # In a north polar stereographic projection the longitude is the angle around the pole, from the meridian lon_0
        longitude[0] = np.mod(LON_0 + np.degrees(np.arctan2(x, -y)), 360)


if __name__ == "__main__":
    write("polar_stereographic_longitude.nc")
