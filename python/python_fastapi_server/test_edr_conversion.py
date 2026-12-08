import json
from pathlib import Path

import netCDF4
import numpy as np
from numpy import ma
from numpy.typing import ArrayLike
import pytest

from routers.netcdf_to_covjson import (
    ROUNDING_BLOCK_SIZE,
    coverage_axis_order,
    coverage_range,
    cube_coverages_json,
    netcdf_to_covjson,
    netcdf_to_cube_coverages,
    range_values,
    round_to_data_precision,
    round_to_data_precision_per_value,
    values_json,
)


def written_values(values: ArrayLike) -> list[float | None]:
    """The values of a range, as the JSON of a cube has them"""
    return json.loads(values_json(range_values(values)))


@pytest.mark.parametrize(
    "values, expected",
    [
        (np.array([[1, 2], [3, 4]]), [1, 2, 3, 4]),
        (ma.array([[1, np.nan], [np.inf, 4]], mask=[[True, False], [False, False]]), [None, None, None, 4]),
        (ma.array([1, 2], mask=True), [None, None]),
    ],
)
def test_range_values_are_null_where_missing(values: ArrayLike, expected: list[float | None]) -> None:
    """Masked, NaN and infinite values are null in the JSON; the values are in C order"""
    assert written_values(values) == expected


def test_values_have_the_precision_of_the_data() -> None:
    """Values are written with the digits the data has, not with the noise of how they are stored"""
    # Packed data unpacked to 64 bit: 38 * 0.1 is 3.8000000000000003
    packed = np.array([38, 0, -694, 1013], dtype=np.int16) * 0.1
    assert values_json(range_values(packed)) == b"[3.8,0.0,-69.4,101.3]"

    # 32 bit floats: the fewest digits that still give the same 32 bit float, instead of 17
    floats = np.array([-21.036102294921875, 6.324615478515625, 3.8, 1.0e-7, 1013.25, 0.1, 3.4e38, 1.5e-40, 16777217.0], dtype=np.float32)
    assert values_json(range_values(floats)).startswith(b"[-21.036102,6.3246155,3.8,")
    assert np.array_equal(np.array(written_values(floats), dtype=np.float32), floats)
    random_floats = np.random.default_rng(1).normal(0, 1e3, 5000).astype(np.float32)
    assert np.array_equal(np.array(written_values(random_floats), dtype=np.float32), random_floats)
    # The same digits as rounding to the fewest of 7, 8 or 9 digits gives, which the coordinates of the axes are written with
    assert written_values(random_floats) == round_to_data_precision(random_floats).tolist()

    # 64 bit floats keep 12 significant digits, whatever their size
    doubles = np.array([123456.789012345, 1.23456789012345e-12, -9.87654321098765e20, 0.0, 5e-324, 1.7e308])
    rounded = round_to_data_precision(doubles)
    assert json.dumps(rounded[:3].tolist()) == "[123456.789012, 1.23456789012e-12, -9.87654321099e+20]"
    assert np.allclose(rounded, doubles, rtol=1e-11, atol=0)
    # Too small or large for a power of ten: as they are
    assert rounded[4] == 5e-324 and rounded[5] == 1.7e308

    # Whole numbers are exact, also with more than 12 digits, like a count, an identifier or a time in milliseconds
    whole = np.array([1234567890123.0, 1716854400123.0, -98765432109876.0, 999999999999999.0, 38.0, -0.0, np.nan, np.inf])
    assert np.array_equal(round_to_data_precision(whole), whole, equal_nan=True)
    assert values_json(range_values(whole[:3])) == b"[1234567890123.0,1716854400123.0,-98765432109876.0]"
    # Other 64 bit values with more than 12 significant digits lose the digits after the 12th
    assert round_to_data_precision(np.array([0.1234567890123456, 1234567890123.5])).tolist() == [0.123456789012, 1234567890120.0]

    # Whole numbers are written as floats: the range is an NdArray of floats
    assert values_json(range_values(np.array([1, 2, 3], dtype=np.int32))) == b"[1.0,2.0,3.0]"


def test_netcdf_conversion_after_dataset_closes() -> None:
    path = Path(__file__).resolve().parents[2] / "data/datasets/testdata.nc"
    with netCDF4.Dataset(path) as dataset:
        variable = dataset.variables["testdata"]
        # The file stores the variable as (x, y); the range has y before x, with x as the last axis
        assert variable.dimensions == ("x", "y")
        expected_values = variable[:].T.ravel()
        expected_shape = list(variable.shape)[::-1]
        metadata = {"testdata": {"dims": {}, "layer": {"variables": [{"standard_name": variable.standard_name}]}}}
        coverages = netcdf_to_covjson(metadata, dataset, {}, {})

    # Serialization must work after the NetCDF dataset is closed.
    result = json.loads(coverages[0].model_dump_json())["ranges"]["testdata"]
    # The values are written with the digits that give the same 32 bit floats
    assert expected_values.dtype == np.float32
    assert np.array_equal(np.array(result["values"], dtype=np.float32), expected_values)
    assert result["shape"] == expected_shape
    assert result["axisNames"] == ["y", "x"]


def test_coverage_axis_order() -> None:
    """The axes of a range are in the order t, z, y, x. x is always last and y second to last, also with other axes."""
    for names, expected in (
        (["z", "t", "y", "x"], ["t", "z", "y", "x"]),
        (["x", "y"], ["y", "x"]),
        (["y", "x", "t"], ["t", "y", "x"]),
        (["t", "x", "y", "z"], ["t", "z", "y", "x"]),
        (["x", "member", "y", "t"], ["t", "member", "y", "x"]),
        (["t", "z", "y", "x"], ["t", "z", "y", "x"]),
    ):
        assert [names[axis] for axis in coverage_axis_order(names)] == expected


def rounding_test_values() -> dict[str, np.ndarray]:
    """Values of more than two blocks of round_to_data_precision, of the kinds that data has, and of every magnitude"""
    rng = np.random.default_rng(7)
    count = 2 * ROUNDING_BLOCK_SIZE + 1234
    special32 = [0.0, -0.0, np.nan, np.inf, -np.inf, 1e-45, 3.4e38, -3.4e38, 9.96921e36, -9999.0, 1e7, 9999999.0, 1e22, 1e23, 0.1, 3.8]
    special64 = [
        0.0,
        -0.0,
        np.nan,
        np.inf,
        -np.inf,
        5e-324,
        1.7e308,
        1e15,
        1e15 + 2,
        123456789012345.678,
        0.1 + 0.2,
        1e-12,
        1e23,
        3.8000000000000003,
    ]
    with np.errstate(invalid="ignore"):
        return {
            "temperature": (283.15 + rng.normal(0, 8, count)).astype("f4"),
            "mostly zero": np.where(rng.random(count) < 0.8, 0, rng.gamma(0.5, 2.0, count)).astype("f4"),
            "with NaN": np.where(rng.random(count) < 0.3, np.nan, rng.normal(0, 30, count)).astype("f4"),
            "more than 7 digits before the decimal point": rng.uniform(1e6, 2e8, count).astype("f4"),
            "two decimals": np.round(rng.normal(15, 10, count), 2).astype("f4"),
            "whole numbers": rng.integers(-5000, 5000, count).astype("f4"),
            "every magnitude of 32 bit": rng.integers(0, 2**32, count, dtype=np.uint64).astype(np.uint32).view(np.float32),
            "special 32 bit values": np.tile(np.array(special32, dtype="f4"), 3),
            "two dimensions": rng.normal(0, 1, (300, 400)).astype("f4"),
            "empty": np.array([], dtype="f4"),
            "packed data": rng.integers(-3000, 3000, count) * 0.1,
            "64 bit with zero and NaN": np.where(
                rng.random(count) < 0.5, 0.0, np.where(rng.random(count) < 0.2, np.nan, rng.normal(0, 1e-3, count))
            ),
            "64 bit whole numbers": rng.integers(-(10**14), 10**14, count).astype("f8"),
            "every magnitude of 64 bit": rng.integers(0, 2**63, count, dtype=np.uint64).view(np.float64),
            "special 64 bit values": np.tile(np.array(special64, dtype="f8"), 3),
        }


@pytest.mark.parametrize("name", list(rounding_test_values()))
def test_rounding_in_blocks_gives_the_same_values(name: str) -> None:
    """round_to_data_precision rounds in blocks, which is faster: every value is bit for bit the value of the rounding per value"""
    values = rounding_test_values()[name]
    with np.errstate(invalid="ignore"):
        rounded = round_to_data_precision(values)
        expected = round_to_data_precision_per_value(values.reshape(-1)).reshape(values.shape)
    assert rounded.shape == values.shape and rounded.dtype == np.float64
    assert np.array_equal(rounded.view(np.uint64), expected.view(np.uint64))


def test_range_values() -> None:
    """The array of values that orjson writes: flat, in C order, NaN where masked, and not the array of the caller"""
    floats = np.array([[1.5, np.nan], [np.inf, 3.799999952316284], [7.25, -2.5]], dtype=np.float32)
    values = ma.masked_array(floats.copy(), mask=[[0, 0], [0, 0], [1, 0]])
    array = range_values(values)
    assert array.dtype == np.float32 and array.shape == (6,) and array.flags.c_contiguous
    assert written_values(values) == [1.5, None, None, 3.8, None, -2.5]
    # The masked value is not changed in the array of the caller
    assert np.array_equal(values.data, floats, equal_nan=True)

    # Without a mask the 32 bit floats are not copied
    assert np.shares_memory(range_values(floats), floats)
    # Another order of the axes, as for a file that stores x before y
    assert written_values(floats.T) == [1.5, None, 7.25, None, 3.8, -2.5]
    # 64 bit floats are rounded to the precision of the data, whole numbers and 16 bit floats become floats
    assert range_values(np.array([38]) * 0.1).dtype == np.float64 and written_values(np.array([38]) * 0.1) == [3.8]
    assert range_values(np.array([1, 2], dtype=np.int16)).dtype == np.float64
    assert range_values(np.array([0.5], dtype=np.float16)).dtype == np.float32
    # Data in the other byte order than that of this computer
    assert written_values(floats.astype(floats.dtype.newbyteorder())) == [1.5, None, None, 3.8, 7.25, -2.5]
    assert written_values(np.array([], dtype=np.float32)) == []


def test_coverage_range_checks_the_shape() -> None:
    """The range of a cube coverage is made without its values, but its shape must still fit their number"""
    assert coverage_range(["y", "x"], [2, 3], 6).model_dump(exclude_none=True) == {
        "type": "NdArray",
        "dataType": "float",
        "axisNames": ["y", "x"],
        "shape": [2, 3],
        "values": [],
    }
    with pytest.raises(ValueError):
        coverage_range(["y", "x"], [2, 3], 5)
    with pytest.raises(ValueError):
        coverage_range(["x"], [2, 3], 6)


def test_cube_coverages_json() -> None:
    """The JSON of a cube, with the values written from arrays, is the JSON of the same coverages with their values as lists"""
    path = Path(__file__).resolve().parents[2] / "data/datasets/testdata.nc"
    with netCDF4.Dataset(path) as dataset:
        variable = dataset.variables["testdata"]
        metadata = {"testdata": {"dims": {}, "layer": {"variables": [{"standard_name": variable.standard_name}]}}}
        cube_coverages = netcdf_to_cube_coverages(metadata, dataset, {}, {})
        number_of_values = variable.size
    assert len(cube_coverages) == 1 and cube_coverages[0].values.size == number_of_values

    def expected(model):
        return json.loads(model.model_dump_json(exclude_none=True, by_alias=True))

    # One coverage
    first = cube_coverages[0]
    text = cube_coverages_json([first])
    assert json.loads(text) == expected(first.with_values())
    assert text.count(b'"values":[') == 3  # of the axes x and y, and of the range
    assert values_json(first.values) in text

    # More than one: a collection, each coverage with its own values. The second has missing values and is small.
    small = first._replace(
        coverage=first.coverage.model_copy(update={"ranges": {"testdata": coverage_range(["y", "x"], [2, 2], 4)}}),
        values=np.array([np.nan, 1e-7, -0.0, 123456.5], dtype=np.float32),
    )
    collection = json.loads(cube_coverages_json([first, small]))
    assert collection["type"] == "CoverageCollection" and list(collection["parameters"]) == ["testdata"]
    assert collection["coverages"] == [expected(first.with_values()), expected(small.with_values())]
    assert collection["coverages"][1]["ranges"]["testdata"]["values"] == [None, 1e-7, -0.0, 123456.5]
    assert len(collection["coverages"][0]["ranges"]["testdata"]["values"]) == number_of_values
