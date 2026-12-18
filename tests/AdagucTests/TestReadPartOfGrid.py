"""
WCS GetCoverage as NetCDF reads only the part of a grid that the coverage needs, for NetCDF files.
"""

import netCDF4
import numpy as np
import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from conftest import make_adaguc_env, update_db

TESTRESULTS = "testresults/TestReadPartOfGrid/"
EXPECTEDOUTPUTS = "expectedoutputs/TestReadPartOfGrid/"


def make_env(dataset: str) -> dict:
    """The environment for a dataset, with its files scanned"""
    env = make_adaguc_env(dataset, TESTRESULTS, EXPECTEDOUTPUTS)
    update_db(env)
    return env


class TestReadPartOfGrid:
    AdagucTestTools().mkdir_p(TESTRESULTS)

    def test_wcs_of_a_part_of_a_knmi_hdf5_grid(self):
        """
        WCS GetCoverage as NetCDF, and so the EDR cube, also reads a part of the grid. A KNMI HDF5 file is read as a
        whole: a coverage of a part of the radar image has a value in every cell.
        """
        env = make_env("adaguc.tests.datapostproc")
        status, data, _ = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.datapostproc&SERVICE=WCS&REQUEST=GetCoverage&COVERAGE=RAD_NL25_PCP_CM&CRS=EPSG%3A4326&FORMAT=NetCDF4"
            "&BBOX=4.5,51.5,5.5,52.5&RESX=0.05&RESY=0.05&time=2021-06-22T20%3A00%3A00Z",
            env=env,
        )
        assert status == 0
        with netCDF4.Dataset("coverage.nc", memory=data) as dataset:
            values = np.ma.filled(dataset.variables["image1.image_data"][:].astype(float), np.nan)
        assert values.shape == (1, 20, 20)
        assert np.isfinite(values).all()
        assert np.nansum(values) == pytest.approx(49.75, abs=0.01)
