"""
Writes the test data for the reader of kerchunk references of adaguc-server:

  netcdf/kerchunktest_classic.nc                 a NetCDF3 file
  netcdf/kerchunktest_netcdf4.nc                 a NetCDF4 file
  references_kerchunk/<name>.nc.kerchunk.json    references to these files, written by kerchunk
  references_virtualizarr/<name>.nc.json         references to these files, written by VirtualiZarr

The tests read every variable with the NetCDF library and through the references, and expect the same.

Both NetCDF files have a temperature and a counts on the same grid, at other times, so that together they are a layer with
five time steps. The files are small but use what makes NetCDF files differ for someone who reads them without the NetCDF
library: record variables with padding and big endian numbers in NetCDF3; chunks, deflate, shuffle, checksums, a chunk that was
never written, a chunk that is only partly used, strings and big endian numbers in NetCDF4.

The references name the NetCDF files relative to themselves (../netcdf/<name>.nc), which adaguc-server supports so that
references can be moved along with their files. kerchunk and VirtualiZarr write absolute paths; these are replaced here.

Needs: netCDF4, numpy, kerchunk, virtualizarr, h5py, scipy, obstore

Usage: python3 create_kerchunk_test_data.py [directory]
"""

import json
import os
import sys
import warnings

import netCDF4
import numpy as np

LATITUDES = np.arange(19) * 0.2 + 50.6
LONGITUDES = np.arange(25) * 0.2 + 3.0
STATIONS = ["De Bilt", "Vlissingen", "Eelde"]
TIME_UNITS = "hours since 2024-06-01 00:00:00"


def temperature_at(step):
    """A field that differs per time step and has missing values in one corner"""
    lon, lat = np.meshgrid(LONGITUDES, LATITUDES)
    field = 283.15 + 8 * np.sin((lon - 3) / 1.5 + step) * np.cos((lat - 50) / 1.2) + step
    field[:3, :4] = np.nan
    return field


def counts_at(step):
    lon, lat = np.meshgrid(np.arange(LONGITUDES.size), np.arange(LATITUDES.size))
    return ((lon * 7 + lat * 3 + step * 11) % 40).astype("i2")


def add_coordinates(dataset, times):
    dataset.createDimension("time", None)
    dataset.createDimension("lat", LATITUDES.size)
    dataset.createDimension("lon", LONGITUDES.size)
    dataset.Conventions = "CF-1.8"
    time = dataset.createVariable("time", "f8", ("time",))
    time.units = TIME_UNITS
    time.standard_name = "time"
    time.calendar = "standard"
    lat = dataset.createVariable("lat", "f8", ("lat",))
    lat.units = "degrees_north"
    lat.standard_name = "latitude"
    lon = dataset.createVariable("lon", "f8", ("lon",))
    lon.units = "degrees_east"
    lon.standard_name = "longitude"
    lat[:] = LATITUDES
    lon[:] = LONGITUDES
    time[:] = times
    return time


def set_attributes(temperature, counts):
    temperature.units = "K"
    temperature.standard_name = "air_temperature"
    temperature.long_name = "Temperature"
    temperature.grid_mapping = "crs"
    temperature.valid_range = np.array([200.0, 330.0], dtype="f4")
    counts.units = "1"
    counts.long_name = "Number of observations"
    counts.grid_mapping = "crs"
    counts.valid_max = np.int16(100)


def add_crs(dataset):
    crs = dataset.createVariable("crs", "i4", ())
    crs.grid_mapping_name = "latitude_longitude"
    crs.semi_major_axis = 6378137.0
    crs.inverse_flattening = 298.257223563
    crs.proj4_params = "+proj=longlat +datum=WGS84 +no_defs"


def write_classic(path):
    """NetCDF3: three record variables (time, temperature and counts), of which counts needs padding in every record"""
    times = [0, 6]
    with netCDF4.Dataset(path, "w", format="NETCDF3_CLASSIC") as dataset:
        dataset.set_fill_off()
        dataset.title = "Test data for the kerchunk reader of adaguc-server, NetCDF3"
        add_coordinates(dataset, times)
        dataset.createDimension("station", len(STATIONS))
        dataset.createDimension("station_name_length", 12)
        temperature = dataset.createVariable("temperature", "f4", ("time", "lat", "lon"), fill_value=-9999.0)
        counts = dataset.createVariable("counts", "i2", ("time", "lat", "lon"), fill_value=-1)
        set_attributes(temperature, counts)
        add_crs(dataset)
        # Not a record variable
        elevation = dataset.createVariable("elevation", "i4", ("lat", "lon"))
        elevation.units = "m"
        elevation.scale_factor = 0.5
        elevation.grid_mapping = "crs"
        elevation[:] = (np.arange(LATITUDES.size * LONGITUDES.size).reshape(LATITUDES.size, LONGITUDES.size) % 300) - 20
        station_name = dataset.createVariable("station_name", "S1", ("station", "station_name_length"))
        station_name[:] = netCDF4.stringtochar(np.array(STATIONS, dtype="S12"))
        for step in range(len(times)):
            temperature[step] = np.nan_to_num(temperature_at(step), nan=-9999.0)
            counts[step] = counts_at(step)


def write_netcdf4(path):
    times = [12, 18, 24]
    with netCDF4.Dataset(path, "w", format="NETCDF4") as dataset:
        dataset.title = "Test data for the kerchunk reader of adaguc-server, NetCDF4"
        add_coordinates(dataset, times)
        dataset.createDimension("station", len(STATIONS))
        # Four chunks per time step, with deflate and shuffle
        temperature = dataset.createVariable(
            "temperature", "f4", ("time", "lat", "lon"), fill_value=-9999.0, chunksizes=(1, 10, 13), zlib=True, complevel=4, shuffle=True
        )
        # One chunk without compression
        counts = dataset.createVariable("counts", "i2", ("time", "lat", "lon"), fill_value=-1, chunksizes=(3, 19, 25))
        set_attributes(temperature, counts)
        add_crs(dataset)
        # Chunks of two time steps, so that the last chunk is partly used; deflate without shuffle
        packed = dataset.createVariable(
            "packed", "i2", ("time", "lat", "lon"), fill_value=-32768, chunksizes=(2, 19, 25), zlib=True, complevel=1, shuffle=False
        )
        packed.set_auto_maskandscale(False)
        packed.units = "K"
        packed.scale_factor = 0.01
        packed.add_offset = 273.15
        packed.grid_mapping = "crs"
        # Not chunked
        quality = dataset.createVariable("quality", "u1", ("lat", "lon"))
        quality.flag_values = np.array([0, 1, 2], dtype="u1")
        quality.flag_meanings = "good suspect bad"
        quality.grid_mapping = "crs"
        quality[:] = (np.arange(LATITUDES.size * LONGITUDES.size).reshape(LATITUDES.size, LONGITUDES.size) % 3).astype("u1")
        # Shuffle, deflate and a checksum per chunk. kerchunk 0.2 leaves out variables with checksums; VirtualiZarr has them.
        checked = dataset.createVariable(
            "checked", "i4", ("lat", "lon"), chunksizes=(10, 25), zlib=True, complevel=6, shuffle=True, fletcher32=True
        )
        checked[:] = np.arange(LATITUDES.size * LONGITUDES.size).reshape(LATITUDES.size, LONGITUDES.size) * 1001
        # Big endian in a NetCDF4 file
        level = dataset.createVariable("level", "i4", ("lat",), endian="big")
        level[:] = np.arange(LATITUDES.size) * 1000 - 5
        station_name = dataset.createVariable("station_name", str, ("station",))
        for index, name in enumerate(STATIONS):
            station_name[index] = name
        for step in range(len(times)):
            # The chunks of the second time step are never written: they read as the fill value
            if step != 1:
                temperature[step] = np.nan_to_num(temperature_at(step + 2), nan=-9999.0)
            counts[step] = counts_at(step + 2)
            packed[step] = np.nan_to_num(np.round((temperature_at(step + 2) - 273.15) / 0.01), nan=-32768).astype("i2")


def make_relative(references, netcdf_path, relative_path):
    """Replaces the absolute path of the NetCDF file in the references by a path relative to the reference file"""
    replaced = 0
    for key, value in references["refs"].items():
        if isinstance(value, list) and value and value[0] in (netcdf_path, "file://" + netcdf_path):
            value[0] = relative_path
            replaced += 1
    return replaced


def write_references(directory, name, classic):
    import kerchunk.hdf
    import kerchunk.netCDF3
    from obstore.store import LocalStore
    from virtualizarr import open_virtual_dataset
    from virtualizarr.parsers import HDFParser, NetCDF3Parser
    from virtualizarr.registry import ObjectStoreRegistry

    netcdf_path = os.path.join(directory, "netcdf", name)
    relative_path = "../netcdf/" + name

    # kerchunk puts arrays of up to 100 bytes in the reference file; for NetCDF3 it compresses these with blosc
    scanner = (
        kerchunk.netCDF3.NetCDF3ToZarr(netcdf_path, inline_threshold=100)
        if classic
        else kerchunk.hdf.SingleHdf5ToZarr(netcdf_path, inline_threshold=100)
    )
    references = scanner.translate()
    replaced = make_relative(references, netcdf_path, relative_path)
    path = os.path.join(directory, "references_kerchunk", name + ".kerchunk.json")
    with open(path, "w") as file:
        json.dump(references, file, indent=1)
    print(f"{path}: {len(references['refs'])} keys, {replaced} references to the NetCDF file")

    # VirtualiZarr puts the coordinates in the reference file. Times are not decoded: that keeps their units as they are.
    registry = ObjectStoreRegistry({"file://": LocalStore()})
    dataset = open_virtual_dataset(
        "file://" + netcdf_path, registry=registry, parser=NetCDF3Parser() if classic else HDFParser(), decode_times=False
    )
    path = os.path.join(directory, "references_virtualizarr", name + ".json")
    dataset.vz.to_kerchunk(path, format="json")
    with open(path) as file:
        references = json.load(file)
    replaced = make_relative(references, netcdf_path, relative_path)
    with open(path, "w") as file:
        json.dump(references, file, indent=1)
    print(f"{path}: {len(references['refs'])} keys, {replaced} references to the NetCDF file")


def main():
    warnings.simplefilter("ignore")
    directory = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(__file__))
    for subdirectory in ("netcdf", "references_kerchunk", "references_virtualizarr"):
        os.makedirs(os.path.join(directory, subdirectory), exist_ok=True)
    write_classic(os.path.join(directory, "netcdf", "kerchunktest_classic.nc"))
    write_netcdf4(os.path.join(directory, "netcdf", "kerchunktest_netcdf4.nc"))
    write_references(directory, "kerchunktest_classic.nc", True)
    write_references(directory, "kerchunktest_netcdf4.nc", False)


if __name__ == "__main__":
    main()
