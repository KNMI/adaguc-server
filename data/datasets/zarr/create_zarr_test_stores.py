"""
Writes the test data for the Zarr reader: one NetCDF file and the same data as Zarr v2 and v3 stores. The tests read the
NetCDF file and each store, and expect the same variables, attributes and data.

The stores are written without the zarr package, so that every part of the format can be chosen. To keep the test data
small there are four stores, and the encoding differs per array (see STORES and STORES_V3 at the end of this script):

- v2_consolidated.zarr: consolidated metadata (.zmetadata). zlib with the shuffle filter, chunks with partial edges, chunks
  that only hold the fill value are not written; reflectivity and extra/humidity with blosc and its own byte shuffle;
  counts without compressor in one chunk
- v2_unconsolidated.zarr: no consolidated metadata. gzip, F order, big endian, dimension separator /; reflectivity and
  counts with zstd, one chunk per time step

Zarr v3, with the metadata as zarr-python 3 and xarray write it:

- v3_consolidated.zarr: consolidated metadata in the zarr.json of the root group, the _FillValue attributes as xarray
  writes them (floats as base64 text). zstd, chunk keys like c/0/1; reflectivity and counts with blosc, the last two
  dimensions stored swapped, chunk keys like c.0.1, one chunk per time step; extra/humidity with the shuffle and zlib
  codecs of numcodecs, as zarr-python names them
- v3_unconsolidated.zarr: no consolidated metadata, the _FillValue attributes as numbers. The dimensions stored in reverse
  order (transpose codec), big endian, gzip followed by a crc32c checksum, chunk keys as in Zarr v2 (0.1); reflectivity
  with the shuffle and zlib codecs of numcodecs, one chunk per time step

Usage (writes next to this script): python3 create_zarr_test_stores.py
zstd and blosc are used through their C libraries (libzstd, libblosc).
"""

import base64
import ctypes
import ctypes.util
import gzip
import json
import os
import shutil
import struct
import zlib

import netCDF4
import numpy as np

OUTPUT_DIR = os.path.dirname(os.path.abspath(__file__))
NETCDF_FILE = os.path.join(OUTPUT_DIR, "zarrtest.nc")

NUM_TIME, NUM_Z, NUM_LAT, NUM_LON, NUM_STATION, NUM_LEVEL = 2, 3, 30, 40, 5, 4


def make_data():
    """The variables as (name, dimensions, numpy array, attributes, zarr fill_value)"""
    rng = np.random.default_rng(42)
    lat = np.linspace(50.0, 55.8, NUM_LAT, dtype="f4")
    lon = np.linspace(2.0, 9.8, NUM_LON, dtype="f4")
    time = np.array([1716854400.0, 1716854700.0], dtype="f8")
    z = np.array([0.5, 1.0, 1.5], dtype="f4")

    temperature = (rng.normal(280, 5, (NUM_TIME, NUM_Z, NUM_LAT, NUM_LON))).astype("f4")
    temperature[:, :, :18, :26] = np.nan  # Whole chunks with only the fill value
    temperature[0, 0, 20, 30] = np.nan

    reflectivity = rng.integers(0, 6000, (NUM_TIME, NUM_Z, NUM_LAT, NUM_LON)).astype("u2")
    reflectivity[:, 1, :, :] = 65535  # A whole level with only the fill value
    reflectivity[1, :, 16:, 25:] = 65535

    counts = rng.integers(-100000, 100000, (NUM_LAT, NUM_LON)).astype("i4")
    flag = (rng.random((NUM_LAT, NUM_LON)) > 0.5).astype("u1")
    names = ["De Bilt", "Cabauw", "Schiphol", "Eelde", "Vlissingen éè"]
    codes = ["DBLT", "CBW", "SPL", "EELD", "VLS"]
    labels = ["bilt", "cabauw", "échi", "eelde", "vliss"]
    humidity = rng.random((NUM_LAT, NUM_LON)).astype("f8")
    level_values = np.array([1000, 850, 500, 250], dtype="i2")

    lat_lon = ["lat", "lon"]
    grid = ["time", "z", "lat", "lon"]
    return [
        ("lat", ["lat"], lat, {"units": "degrees_north", "standard_name": "latitude"}, "NaN"),
        ("lon", ["lon"], lon, {"units": "degrees_east", "standard_name": "longitude"}, "NaN"),
        ("time", ["time"], time, {"units": "seconds since 1970-01-01 00:00:00", "standard_name": "time"}, "NaN"),
        ("z", ["z"], z, {"units": "km", "long_name": "height"}, "NaN"),
        ("temperature", grid, temperature, {"units": "K", "standard_name": "air_temperature", "_FillValue": "NaN", "valid_range": [200.0, 350.0]}, "NaN"),
        ("reflectivity", grid, reflectivity, {"units": "dBZ", "scale_factor": 0.01, "add_offset": -30.0, "_FillValue": 65535, "flag_values": [1, 2, 3]}, 65535),
        ("counts", lat_lon, counts, {"long_name": "counts", "big_number": 5000000000}, None),
        ("flag", lat_lon, flag, {"long_name": "a flag"}, None),
        ("station_name", ["station"], names, {"long_name": "station name"}, None),
        ("station_code", ["station"], codes, {"long_name": "station code"}, None),
        ("station_label", ["station"], labels, {"long_name": "station label"}, None),
        ("extra/humidity", lat_lon, humidity, {"units": "1", "_FillValue": -1.0}, -1.0),
        ("extra/level_values", ["level"], level_values, {"units": "hPa"}, None),
    ]


GLOBAL_ATTRIBUTES = {"Conventions": "CF-1.8", "title": "Zarr reader test data", "version": 3}


def write_netcdf(variables):
    with netCDF4.Dataset(NETCDF_FILE, "w") as dataset:
        dataset.setncatts(GLOBAL_ATTRIBUTES)
        dataset.setncattr_string("keywords", ["zarr", "test"])
        extra = dataset.createGroup("extra")
        for name, size in [("time", NUM_TIME), ("z", NUM_Z), ("lat", NUM_LAT), ("lon", NUM_LON), ("station", NUM_STATION)]:
            dataset.createDimension(name, size)
        extra.createDimension("level", NUM_LEVEL)
        for name, dimensions, data, attributes, _ in variables:
            group = extra if name.startswith("extra/") else dataset
            short_name = name.split("/")[-1]
            if isinstance(data, list):
                variable = group.createVariable(short_name, str, dimensions)
                for index, text in enumerate(data):
                    variable[index] = text
            else:
                fill = attributes.get("_FillValue")
                fill_value = np.nan if fill == "NaN" else fill
                variable = group.createVariable(short_name, data.dtype, dimensions, fill_value=fill_value)
                variable.set_auto_maskandscale(False)
                variable[:] = data
            for key, value in attributes.items():
                if key != "_FillValue":
                    variable.setncattr(key, value)


class Encoding:
    """How an array of a Zarr v2 store is written"""

    def __init__(self, compressor, filters=None, order="C", byte_order="<", separator=".", chunking="small"):
        self.compressor = compressor
        self.filters = filters
        self.order = order
        self.byte_order = byte_order
        self.separator = separator
        self.chunking = chunking


class Store:
    """A store: the encoding of its arrays, and of the arrays that are written in another way"""

    def __init__(self, name, default, arrays=None, consolidated=True, base64_fill_value=True):
        self.name = name
        self.default = default
        self.arrays = arrays or {}
        self.consolidated = consolidated
        self.base64_fill_value = base64_fill_value  # Zarr v3 only

    def encoding(self, array_name):
        return self.arrays.get(array_name, self.default)


def load_library(name):
    path = ctypes.util.find_library(name)
    if path is None:
        raise RuntimeError(f"lib{name} is needed to write the test stores")
    return ctypes.CDLL(path)


def compress(data: bytes, compressor, element_size):
    if compressor is None:
        return data
    if compressor["id"] == "zlib":
        return zlib.compress(data, compressor["level"])
    if compressor["id"] == "gzip":
        return gzip.compress(data, compressor["level"], mtime=0)
    if compressor["id"] == "zstd":
        zstd = load_library("zstd")
        zstd.ZSTD_compressBound.restype = ctypes.c_size_t
        zstd.ZSTD_compress.restype = ctypes.c_size_t
        bound = zstd.ZSTD_compressBound(ctypes.c_size_t(len(data)))
        output = ctypes.create_string_buffer(bound)
        size = zstd.ZSTD_compress(output, ctypes.c_size_t(bound), data, ctypes.c_size_t(len(data)), compressor["level"])
        return output.raw[:size]
    if compressor["id"] == "blosc":
        blosc = load_library("blosc")
        blosc.blosc_set_compressor(compressor["cname"].encode())
        output = ctypes.create_string_buffer(len(data) + 16)
        size = blosc.blosc_compress(compressor["clevel"], compressor["shuffle"], element_size, ctypes.c_size_t(len(data)), data, output, ctypes.c_size_t(len(data) + 16))
        if size <= 0:
            raise RuntimeError("blosc_compress failed")
        return output.raw[:size]
    raise ValueError(compressor)


def shuffle(data: bytes, element_size):
    count = len(data) // element_size
    return np.frombuffer(data, dtype="u1").reshape(count, element_size).T.tobytes()


def encode_vlen_utf8(strings):
    parts = [np.uint32(len(strings)).tobytes()]
    for text in strings:
        encoded = text.encode("utf-8")
        parts.append(np.uint32(len(encoded)).tobytes() + encoded)
    return b"".join(parts)


def chunk_shape(encoding, shape):
    if encoding.chunking == "single" or len(shape) < 2:
        return list(shape)
    if encoding.chunking == "per_time":
        return [1] * (len(shape) - 2) + list(shape[-2:])
    if encoding.chunking == "odd":
        sizes = {4: [2, 3, 20, 17], 2: [20, 17]}
        return sizes[len(shape)]
    sizes = {4: [1, 2, 16, 25], 2: [16, 25]}
    return sizes[len(shape)]


def zarr_dtype(name, data, encoding):
    """The dtype as written in .zarray, the numpy dtype of the chunks, and the filters"""
    if name == "station_name":
        return "|O", None, [{"id": "vlen-utf8"}]
    if name == "station_code":
        dtype = np.dtype("S4")
    elif name == "station_label":
        dtype = np.dtype(f"{encoding.byte_order}U6")
    elif name == "flag":
        dtype = np.dtype("?")
    else:
        dtype = data.dtype.newbyteorder(encoding.byte_order) if data.dtype.itemsize > 1 else data.dtype
    # Like numcodecs, the shuffle filter works on the size of the elements of the array
    filters = [{**f, "elementsize": dtype.itemsize} if f["id"] == "shuffle" else f for f in encoding.filters or []]
    return dtype.str, dtype, filters


def write_store(variables, store):
    store_path = os.path.join(OUTPUT_DIR, store.name)
    shutil.rmtree(store_path, ignore_errors=True)
    os.makedirs(store_path)
    metadata = {}

    def put_json(key, value):
        metadata[key] = value
        path = os.path.join(store_path, key)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as file:
            json.dump(value, file, indent=2)

    put_json(".zgroup", {"zarr_format": 2})
    put_json(".zattrs", {**GLOBAL_ATTRIBUTES, "keywords": ["zarr", "test"]})
    put_json("extra/.zgroup", {"zarr_format": 2})
    put_json("extra/.zattrs", {"description": "a group"})

    for name, dimensions, data, attributes, fill_value in variables:
        encoding = store.encoding(name)
        dtype_text, chunk_dtype, filters = zarr_dtype(name, data, encoding)
        is_strings = isinstance(data, list)
        array = np.array(data, dtype=object) if is_strings else data
        shape = list(array.shape)
        chunks = chunk_shape(encoding, shape)
        if is_strings:
            fill_value = None
        put_json(
            f"{name}/.zarray",
            {
                "zarr_format": 2,
                "shape": shape,
                "chunks": chunks,
                "dtype": dtype_text,
                "fill_value": fill_value,
                "order": encoding.order,
                "compressor": encoding.compressor,
                "filters": filters or None,
                "dimension_separator": encoding.separator,
            },
        )
        put_json(f"{name}/.zattrs", {**attributes, "_ARRAY_DIMENSIONS": dimensions})

        grid = [range((size + chunk - 1) // chunk) for size, chunk in zip(shape, chunks)]
        for chunk_index in np.ndindex(*[len(r) for r in grid]):
            selection = tuple(slice(i * c, min((i + 1) * c, s)) for i, c, s in zip(chunk_index, chunks, shape))
            part = array[selection]
            if not is_strings and fill_value is not None:
                fill = np.nan if fill_value == "NaN" else fill_value
                if np.all(part == fill) or (fill_value == "NaN" and np.all(np.isnan(part))):
                    continue  # Chunks with only the fill value are not written
            # A chunk always has the full chunk shape; the part outside the array is padding
            if is_strings and chunk_dtype is None:
                padded = np.full(chunks, "", dtype=object)
                padded[tuple(slice(0, n) for n in part.shape)] = part
                raw = encode_vlen_utf8(list(padded.ravel(order=encoding.order)))
                element_size = 1
            else:
                padded = np.zeros(chunks, dtype=chunk_dtype)
                padded[tuple(slice(0, n) for n in part.shape)] = part
                raw = padded.tobytes(order=encoding.order)
                element_size = chunk_dtype.itemsize
            for chunk_filter in filters or []:
                if chunk_filter["id"] == "shuffle" and chunk_filter["elementsize"] > 1:
                    raw = shuffle(raw, chunk_filter["elementsize"])
            key = encoding.separator.join(str(i) for i in chunk_index)
            path = os.path.join(store_path, name, key)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as file:
                file.write(compress(raw, encoding.compressor, element_size))

    if store.consolidated:
        with open(os.path.join(store_path, ".zmetadata"), "w") as file:
            json.dump({"metadata": metadata, "zarr_consolidated_format": 1}, file, indent=2)


class EncodingV3:
    """How an array of a Zarr v3 store is written"""

    def __init__(self, codecs, endian="little", transpose=None, key_encoding="default", separator="/", chunking="small"):
        self.codecs = codecs  # The codecs that work on the bytes of a chunk, in the order of encoding
        self.endian = endian
        self.transpose = transpose  # None, "reversed" or "swap_last_two"
        self.key_encoding = key_encoding
        self.separator = separator
        self.chunking = chunking


def crc32c(data: bytes) -> int:
    """CRC-32C (Castagnoli), the checksum of the crc32c codec"""
    table = getattr(crc32c, "table", None)
    if table is None:
        table = []
        for index in range(256):
            value = index
            for _ in range(8):
                value = (value >> 1) ^ 0x82F63B78 if value & 1 else value >> 1
            table.append(value)
        crc32c.table = table
    value = 0xFFFFFFFF
    for byte in data:
        value = table[(value ^ byte) & 0xFF] ^ (value >> 8)
    return value ^ 0xFFFFFFFF


def encode_v3(raw: bytes, codecs, element_size):
    """Applies the codecs that work on the bytes of a chunk"""
    for codec in codecs:
        name, configuration = codec["name"], codec.get("configuration", {})
        if name == "gzip":
            raw = gzip.compress(raw, configuration["level"], mtime=0)
        elif name == "zstd":
            raw = compress(raw, {"id": "zstd", "level": configuration["level"]}, element_size)
        elif name == "blosc":
            shuffle_mode = {"noshuffle": 0, "shuffle": 1, "bitshuffle": 2}[configuration["shuffle"]]
            raw = compress(raw, {"id": "blosc", "cname": configuration["cname"], "clevel": configuration["clevel"], "shuffle": shuffle_mode}, configuration["typesize"])
        elif name == "crc32c":
            raw = raw + crc32c(raw).to_bytes(4, "little")
        elif name == "numcodecs.shuffle":
            if configuration["elementsize"] > 1:
                raw = shuffle(raw, configuration["elementsize"])
        elif name == "numcodecs.zlib":
            raw = zlib.compress(raw, configuration["level"])
        else:
            raise ValueError(codec)
    return raw


def data_type_v3(name, data, encoding):
    """The data type as written in zarr.json, the numpy dtype of the chunks, and the fill value of an array without one"""
    if name == "station_name":
        return "string", None, ""
    if name == "station_code":
        return {"name": "null_terminated_bytes", "configuration": {"length_bytes": 4}}, np.dtype("S4"), ""
    byte_order = ">" if encoding.endian == "big" else "<"
    if name == "station_label":
        return {"name": "fixed_length_utf32", "configuration": {"length_bytes": 24}}, np.dtype(f"{byte_order}U6"), ""
    if name == "flag":
        return "bool", np.dtype("?"), False
    names = {"f4": "float32", "f8": "float64", "i2": "int16", "u2": "uint16", "i4": "int32", "u1": "uint8"}
    dtype = data.dtype.newbyteorder(byte_order) if data.dtype.itemsize > 1 else data.dtype
    return names[data.dtype.str[1:]], dtype, 0


def fill_value_attribute_v3(value, dtype, base64_fill_value):
    """The _FillValue attribute: as xarray writes it in Zarr v3 (floats as the base64 text of a little endian double), or as a number"""
    number = float("nan") if value == "NaN" else value
    if dtype.kind != "f":
        return int(number)
    if base64_fill_value:
        return base64.standard_b64encode(struct.pack("<d", float(number))).decode()
    return "NaN" if value == "NaN" else float(number)


def write_store_v3(variables, store):
    store_path = os.path.join(OUTPUT_DIR, store.name)
    shutil.rmtree(store_path, ignore_errors=True)
    os.makedirs(store_path)
    nodes = {
        "": {"attributes": {**GLOBAL_ATTRIBUTES, "keywords": ["zarr", "test"]}, "zarr_format": 3, "node_type": "group"},
        "extra": {"attributes": {"description": "a group"}, "zarr_format": 3, "node_type": "group"},
    }

    for name, dimensions, data, attributes, fill_value in variables:
        encoding = store.encoding(name)
        data_type, chunk_dtype, default_fill_value = data_type_v3(name, data, encoding)
        is_strings = isinstance(data, list)
        array = np.array(data, dtype=object) if is_strings else data
        shape = list(array.shape)
        chunks = chunk_shape(encoding, shape)
        order = None
        if encoding.transpose == "reversed":
            order = list(range(len(shape)))[::-1]
        elif encoding.transpose == "swap_last_two" and len(shape) > 1:
            order = list(range(len(shape) - 2)) + [len(shape) - 1, len(shape) - 2]

        # Every array of Zarr v3 has a fill value; what is missing data is told by the _FillValue attribute
        attributes = dict(attributes)
        if "_FillValue" in attributes:
            attributes["_FillValue"] = fill_value_attribute_v3(attributes["_FillValue"], data.dtype, store.base64_fill_value)
        if is_strings or fill_value is None:
            fill_value = default_fill_value
        element_size = 1 if chunk_dtype is None else chunk_dtype.itemsize
        codecs = []
        if order is not None:
            codecs.append({"name": "transpose", "configuration": {"order": order}})
        if chunk_dtype is None:
            codecs.append({"name": "vlen-utf8", "configuration": {}})
        elif name == "station_code" or element_size == 1:
            codecs.append({"name": "bytes"})
        else:
            codecs.append({"name": "bytes", "configuration": {"endian": encoding.endian}})
        # Like zarr-python, blosc and the shuffle of numcodecs work on the size of the elements of the array
        for codec in encoding.codecs:
            configuration = dict(codec.get("configuration", {}))
            if codec["name"] == "blosc":
                configuration["typesize"] = element_size
            if codec["name"] == "numcodecs.shuffle":
                configuration["elementsize"] = element_size
            codecs.append({"name": codec["name"], "configuration": configuration} if configuration else {"name": codec["name"]})
        bytes_codecs = codecs[(1 if order is None else 2) :]

        nodes[name] = {
            "shape": shape,
            "data_type": data_type,
            "chunk_grid": {"name": "regular", "configuration": {"chunk_shape": chunks}},
            "chunk_key_encoding": {"name": encoding.key_encoding, "configuration": {"separator": encoding.separator}},
            "fill_value": fill_value,
            "codecs": codecs,
            "attributes": attributes,
            "dimension_names": dimensions,
            "zarr_format": 3,
            "node_type": "array",
            "storage_transformers": [],
        }

        grid = [range((size + chunk - 1) // chunk) for size, chunk in zip(shape, chunks)]
        for chunk_index in np.ndindex(*[len(r) for r in grid]):
            selection = tuple(slice(i * c, min((i + 1) * c, s)) for i, c, s in zip(chunk_index, chunks, shape))
            part = array[selection]
            if not is_strings:
                fill = np.nan if fill_value == "NaN" else fill_value
                if np.all(part == fill) or (fill_value == "NaN" and np.all(np.isnan(part))):
                    continue  # Chunks with only the fill value are not written
            # A chunk always has the full chunk shape; the part outside the array is padding
            padded = np.full(chunks, "", dtype=object) if chunk_dtype is None else np.zeros(chunks, dtype=chunk_dtype)
            padded[tuple(slice(0, n) for n in part.shape)] = part
            if order is not None:
                padded = padded.transpose(order)
            raw = encode_vlen_utf8(list(padded.ravel())) if chunk_dtype is None else padded.tobytes(order="C")
            numbers = encoding.separator.join(str(i) for i in chunk_index)
            key = numbers if encoding.key_encoding == "v2" else encoding.separator.join(["c", numbers])
            path = os.path.join(store_path, name, key)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as file:
                file.write(encode_v3(raw, bytes_codecs, element_size))

    for path, node in nodes.items():
        os.makedirs(os.path.join(store_path, path), exist_ok=True)
        if path == "" and store.consolidated:
            # As zarr-python writes it: the metadata of everything below the root group, in the zarr.json of the root group
            metadata = {key: value for key, value in nodes.items() if key != ""}
            node = {**node, "consolidated_metadata": {"kind": "inline", "must_understand": False, "metadata": metadata}}
        with open(os.path.join(store_path, path, "zarr.json"), "w") as file:
            json.dump(node, file, indent=2)


BLOSC = Encoding({"id": "blosc", "cname": "lz4", "clevel": 5, "shuffle": 1, "blocksize": 0})
ZSTD = Encoding({"id": "zstd", "level": 3}, chunking="per_time")

STORES = [
    Store(
        "v2_consolidated.zarr",
        Encoding({"id": "zlib", "level": 4}, filters=[{"id": "shuffle"}]),
        {"reflectivity": BLOSC, "extra/humidity": BLOSC, "counts": Encoding(None, chunking="single")},
    ),
    Store(
        "v2_unconsolidated.zarr",
        Encoding({"id": "gzip", "level": 5}, order="F", byte_order=">", separator="/", chunking="odd"),
        {"reflectivity": ZSTD, "counts": ZSTD},
        consolidated=False,
    ),
]

BLOSC_V3 = EncodingV3(
    [{"name": "blosc", "configuration": {"cname": "lz4", "clevel": 5, "shuffle": "shuffle", "blocksize": 0}}],
    transpose="swap_last_two",
    separator=".",
    chunking="per_time",
)
NUMCODECS_V3 = [{"name": "numcodecs.shuffle"}, {"name": "numcodecs.zlib", "configuration": {"level": 4}}]

STORES_V3 = [
    Store(
        "v3_consolidated.zarr",
        EncodingV3([{"name": "zstd", "configuration": {"level": 3, "checksum": False}}]),
        {"reflectivity": BLOSC_V3, "counts": BLOSC_V3, "extra/humidity": EncodingV3(NUMCODECS_V3)},
    ),
    Store(
        "v3_unconsolidated.zarr",
        EncodingV3([{"name": "gzip", "configuration": {"level": 5}}, {"name": "crc32c"}], endian="big", transpose="reversed", key_encoding="v2", separator=".", chunking="odd"),
        {"reflectivity": EncodingV3(NUMCODECS_V3, chunking="per_time")},
        consolidated=False,
        base64_fill_value=False,
    ),
]


if __name__ == "__main__":
    variables = make_data()
    write_netcdf(variables)
    for store in STORES:
        write_store(variables, store)
    for store in STORES_V3:
        write_store_v3(variables, store)
    print("Wrote", NETCDF_FILE, "and", ", ".join(store.name for store in STORES + STORES_V3))
