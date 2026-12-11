import json
from pathlib import Path

import netCDF4
import numpy as np
import orjson
from numpy import ma
from numpy.typing import ArrayLike
import pytest

from routers.netcdf_to_covjson import coverage_values, cube_coverages_json, netcdf_to_covjson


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


def test_netcdf_conversion_after_dataset_closes() -> None:
    path = Path(__file__).resolve().parents[2] / "data/datasets/testdata.nc"
    with netCDF4.Dataset(path) as dataset:
        variable = dataset.variables["testdata"]
        expected_values = variable[:].ravel().tolist()
        expected_shape = list(variable.shape)
        metadata = {"testdata": {"dims": {}, "layer": {"variables": [{"standard_name": variable.standard_name}]}}}
        coverages = netcdf_to_covjson(metadata, dataset, {}, {})

    # Serialization must work after the NetCDF dataset is closed.
    result = json.loads(cube_coverages_json(coverages))["ranges"]["testdata"]
    # 32 bit floats are written with the fewest digits that give the same float: 3.8, not 3.799999952316284
    assert np.array(result["values"], dtype=np.float32).tolist() == expected_values
    assert b"3.799999952316284" not in orjson.dumps(coverage_values(np.float32([3.8])), option=orjson.OPT_SERIALIZE_NUMPY)
    assert result["shape"] == expected_shape
