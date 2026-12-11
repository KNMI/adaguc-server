import json
from pathlib import Path

import netCDF4
import numpy as np
import orjson
from numpy import ma
from numpy.typing import ArrayLike
import pytest

from routers.netcdf_to_covjson import coverage_values, cube_coverages_json, netcdf_to_covjson, round_to_data_precision


@pytest.mark.parametrize(
    "values, expected",
    [
        (np.array([[1, 2], [3, 4]]), [1, 2, 3, 4]),
        (ma.array([[1, np.nan], [np.inf, 4]], mask=[[True, False], [False, False]]), [None, None, None, 4]),
        (ma.array([1, 2], mask=True), [None, None]),
    ],
)
def test_coverage_values(values: ArrayLike, expected: list[float | None]) -> None:
    # As orjson writes the array of values
    assert json.loads(orjson.dumps(coverage_values(values), option=orjson.OPT_SERIALIZE_NUMPY)) == expected


def test_values_have_the_precision_of_the_data() -> None:
    """64 bit values are written with the digits the data has, not with the noise of how they are stored"""
    # Packed data unpacked to 64 bit, like 38 * 0.1 = 3.8000000000000003: 12 significant digits. More values than one block.
    packed = np.arange(-40000, 40000) * 0.1
    assert round_to_data_precision(packed).tolist() == [float(f"{value:.11e}") for value in packed.tolist()]
    # Also very small and large values. Whole numbers are exact, also with more than 12 digits, like a time in milliseconds.
    doubles = np.array([1.23456789012345e-12, -9.87654321098765e20, 1234567890123.5, 1716854400123.0, 5e-324])
    assert round_to_data_precision(doubles).tolist() == [1.23456789012e-12, -9.87654321099e20, 1234567890120.0, 1716854400123.0, 5e-324]


def test_netcdf_conversion_after_dataset_closes() -> None:
    path = Path(__file__).resolve().parents[2] / "data/datasets/testdata.nc"
    with netCDF4.Dataset(path) as dataset:
        variable = dataset.variables["testdata"]
        # The file stores the variable as (x, y); the range has y before x, with x as the last axis
        expected_values = variable[:].T.ravel().tolist()
        expected_shape = list(variable.shape)[::-1]
        metadata = {"testdata": {"dims": {}, "layer": {"variables": [{"standard_name": variable.standard_name}]}}}
        coverages = netcdf_to_covjson(metadata, dataset, {}, {})

    # Serialization must work after the NetCDF dataset is closed.
    result = json.loads(cube_coverages_json(coverages))["ranges"]["testdata"]
    # 32 bit floats are written with the fewest digits that give the same float: 3.8, not 3.799999952316284
    assert np.array(result["values"], dtype=np.float32).tolist() == expected_values
    assert b"3.799999952316284" not in orjson.dumps(coverage_values(np.float32([3.8])), option=orjson.OPT_SERIALIZE_NUMPY)
    assert result["shape"] == expected_shape
    assert result["axisNames"] == ["y", "x"]
