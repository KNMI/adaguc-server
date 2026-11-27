"""
GetMap reads only the part of a grid that the image shows, when the image is the same as with the whole grid. That
makes a zoomed in image of a large grid much faster, mostly for compressed files whose chunks hold many levels or
time steps.

The expected images of these tests are made with the whole grid read, so each test shows that the part gives the same
image, to the pixel. The log tells whether a part was read.
"""

import os

import netCDF4
import numpy as np
import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from conftest import make_adaguc_env, run_adaguc_and_compare_image, update_db

TESTRESULTS = "testresults/TestReadPartOfGrid/"
EXPECTEDOUTPUTS = "expectedoutputs/TestReadPartOfGrid/"

AHN = "adaguc.tests.ahn_utrechtse_heuvelrug_500m"
AHN_GETMAP = f"DATASET={AHN}&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ahn_utrechtseheuvelrug_500m&WIDTH=512&HEIGHT=512&CRS=EPSG%3A3857&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF"
# The middle of the AHN grid, and an area over its north east corner
AHN_MIDDLE = "&BBOX=628972.4394948492,6820637.700284561,668755.6920311508,6858280.533925438"
AHN_CORNER = "&BBOX=683966.935647972,6872673.382082243,742471.718789592,6928030.49037765"
TESTDATA_GETMAP = "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&FORMAT=image/png&TRANSPARENT=TRUE"


# Not a dataset: a file that is given in the request, with the styles that adaguc-server makes for it
AUTORESOURCE = "autoresource"


def make_env(dataset: str) -> dict:
    """The environment for a dataset, with its files scanned"""
    if dataset == AUTORESOURCE:
        env = make_adaguc_env("", TESTRESULTS, EXPECTEDOUTPUTS)
        env["ADAGUC_CONFIG"] = os.environ["ADAGUC_PATH"] + "/data/config/adaguc.autoresource.xml"
        return env
    env = make_adaguc_env(dataset, TESTRESULTS, EXPECTEDOUTPUTS)
    update_db(env)
    return env


def reads_part_of_grid() -> bool:
    """The last request read a part of the grid, according to its log"""
    return "of the grid of" in AdagucTestTools().getLogFile()


class TestReadPartOfGrid:
    AdagucTestTools().mkdir_p(TESTRESULTS)

    @pytest.mark.parametrize(
        ("name", "dataset", "query"),
        [
            # Every pixel is one cell
            ("ahn_nearest", AHN, AHN_GETMAP + "&STYLES=style_colormapped_nearest_elevation" + AHN_MIDDLE),
            # Between the centres of four cells, with contour lines
            ("ahn_bilinear_contours", AHN, AHN_GETMAP + "&STYLES=style_colormapped_bilinear_multicolor_contours&BBOX=672265.979019648,6852744.823095897,695667.892276296,6874887.66641406"),
            # Hill shading uses the cells up to three further
            ("ahn_hillshaded", AHN, AHN_GETMAP + "&STYLES=style_hillshaded_opaque/hillshaded" + AHN_MIDDLE),
            # A smoothing filter uses the cells within its radius; and another projection, around the pole
            (
                "contour_smooth_polar",
                "adaguc.tests.contourtest",
                "DATASET=adaguc.tests.contourtest&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=air_temperature_hagl_contourtest&STYLES=temperature_contour_smooth"
                "&WIDTH=575&HEIGHT=668&CRS=EPSG:32661&BBOX=-3250995.7460067,1305245.1512334,-2583241.1787552,1880133.1892644&FORMAT=image/png&TRANSPARENT=FALSE",
            ),
            # Shaded intervals and contour lines, in longitude and latitude
            (
                "testdata_shadedcontour",
                "adaguc.tests.legacybilinearrender",
                "DATASET=adaguc.tests.legacybilinearrender&" + TESTDATA_GETMAP + "&BBOX=44.85,-10.2,60.15,10.2&STYLES=legacy_scalar%2Fshadedcontour",
            ),
            # The same grid with nearest neighbour, over an edge of the grid
            ("testdata_nearest_edge_of_the_grid", "adaguc.tests.legacybilinearrender", "DATASET=adaguc.tests.legacybilinearrender&" + TESTDATA_GETMAP + "&BBOX=58,-32,72,-4&STYLES=legacy_scalar%2Fnearest"),
            # The edge of the grid: the part ends where the grid ends
            ("ahn_nearest_corner_of_the_grid", AHN, AHN_GETMAP + "&STYLES=style_colormapped_nearest_elevation" + AHN_CORNER),
        ],
    )
    def test_getmap_of_a_part_of_the_grid_is_the_same_image(self, name: str, dataset: str, query: str):
        """Reads a part of the grid, and gives the same image as with the whole grid"""
        env = make_env(dataset)
        run_adaguc_and_compare_image(env, f"part_of_grid_{name}.png", query)
        assert reads_part_of_grid()

    @pytest.mark.parametrize(
        ("name", "dataset", "query"),
        [
            # At the edge of the grid, hill shading takes cells from the other side of the grid
            ("ahn_hillshaded_corner_of_the_grid", AHN, AHN_GETMAP + "&STYLES=style_hillshaded_opaque/hillshaded" + AHN_CORNER),
            # The legend of this style has no scale: it stretches to the lowest and highest value of the whole grid
            ("testdata_legend_of_the_whole_grid", AUTORESOURCE, "source=testdata.nc&" + TESTDATA_GETMAP + "&BBOX=44.85,-10.2,60.15,10.2&STYLES=auto%2Fnearest"),
            # A KNMI HDF5 file: its coordinates cannot be read again for a part
            (
                "radar_hdf5",
                "adaguc.tests.datapostproc",
                "DATASET=adaguc.tests.datapostproc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=RAD_NL25_PCP_CM&WIDTH=256&HEIGHT=326&CRS=EPSG%3A3857"
                "&BBOX=640003.5978446663,6667991.832635226,720095.5877879262,6770065.868102938&STYLES=radar%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&time=2021-06-22T20%3A00%3A00Z",
            ),
            # The whole grid is in the image
            ("ahn_whole_grid", AHN, AHN_GETMAP + "&STYLES=style_colormapped_nearest_elevation&BBOX=586000,6790000,746000,6950000"),
        ],
    )
    def test_getmap_that_needs_the_whole_grid(self, name: str, dataset: str, query: str):
        """Does not read a part of the grid, where the image would not be the same or the file cannot be read in parts"""
        env = make_env(dataset)
        run_adaguc_and_compare_image(env, f"whole_grid_{name}.png", query)
        assert not reads_part_of_grid()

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
