# pylint: disable=unused-variable
# pylint: disable=invalid-name

"""
Run test for tiling system of adaguc-server
"""

import json
import os
import shutil
import unittest
from adaguc.AdagucTestTools import AdagucTestTools

from conftest import (
    clean_temp_dir,
    make_adaguc_env,
    run_adaguc_and_compare_image,
    update_db,
)

ADAGUC_PATH = os.environ["ADAGUC_PATH"]


class TestWMSTiling(unittest.TestCase):
    """
    The class for testing tiling
    """

    testresultspath = "testresults/TestWMSTiling/"
    expectedoutputsspath = "expectedoutputs/TestWMSTiling/"
    env = {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml"}
    AdagucTestTools().mkdir_p(testresultspath)

    def test_WMSGetMap_testdatanc_notiling(self):
        """
        Testing standard functionality without tiling
        """
        AdagucTestTools().cleanTempDir()

        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testtiling.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_TestWMSTilingWMSGetMap_testdatanc-notiling.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testtiling&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdatant&WIDTH=256&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            showLogOnError=True,
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_tiling(self):
        """
        Testing tiling using the createtiles command
        """
        AdagucTestTools().cleanTempDir()

        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testtiling.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_TestWMSTilingWMSGetMap_testdatanc-notiling.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testtiling&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdatant&WIDTH=256&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            showLogOnError=True,
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

        AdagucTestTools().mkdir_p(os.environ["ADAGUC_TMP"] + "/tiling/")
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testtiling.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=["--createtiles", "--config", config], env=self.env, isCGI=False, showLogOnError=True, showLog=False
        )
        self.assertEqual(status, 0)

        filename = "test_TestWMSTilingWMSGetMap_testdatanc.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testtiling&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            showLogOnError=True,
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_tiling_optimizeextent(self):
        """
        Tiling with optimizeextent="true" gives the same map as test_WMSGetMap_testdatanc_tiling.
        """
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testtiling.optimizeextent.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        tilepath = os.environ["ADAGUC_TMP"] + "/tiling_optimizeextent/"
        AdagucTestTools().mkdir_p(tilepath)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=["--createtiles", "--config", config], env=self.env, isCGI=False, showLogOnError=True, showLog=False
        )
        self.assertEqual(status, 0)
        self.assertTrue(len([name for name in os.listdir(tilepath) if name.endswith("tile.nc")]) > 0)

        filename = "test_TestWMSTilingWMSGetMap_testdatanc-optimizeextent.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testtiling.optimizeextent&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            showLogOnError=True,
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        # The expected output of the tiling without optimizeextent
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + "test_TestWMSTilingWMSGetMap_testdatanc.png", self.testresultspath + filename)
        )

    def test_WMSGetMap_testdatanc_autotiling(self):
        """
        Testing auto tiling, tiling done during --updatedb
        """
        AdagucTestTools().cleanTempDir()

        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testautotiling.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_TestWMSTilingWMSGetMap_testdatanc-autotiling.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testautotiling&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            showLogOnError=True,
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_tiling_satcomp_png(self):
        """
        Test tile for satcomp png's
        """
        clean_temp_dir()
        env = make_adaguc_env("adaguc.tests.tiling_satcomppng.xml", self.testresultspath, self.expectedoutputsspath)
        # Check if there are no tiles
        files = [f for f in os.listdir(os.getenv("ADAGUC_TMP")) if f.endswith("tile.nc")]
        assert len(files) == 0
        update_db(env)
        # Check if there are three tiles
        files = [f for f in os.listdir(os.getenv("ADAGUC_TMP")) if f.endswith("tile.nc")]
        assert len(files) == 3
        run_adaguc_and_compare_image(
            env,
            "test_tiling_satcomp_png.png",
            "DATASET=adaguc.tests.tiling_satcomppng&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=MTG-FCI-FD_eur_atlantic_1km_true_color&WIDTH=688&HEIGHT=959&CRS=EPSG%3A3857&BBOX=-1649522.0372212431,3614598.9628729257,2283086.7198879756,9096244.018203944&STYLES=default&FORMAT=image/png&TRANSPARENT=TRUE&&time=2026-03-17T12%3A40%3A00Z&0.5279499342913613",
        )

    def test_tiling_satcomp_nc(self):
        """
        Test tile for satcomp nc's, including a datapostproc to convert Kelvin to Celsius
        """
        clean_temp_dir()
        env = make_adaguc_env("adaguc.tests.tiling_satcomp_nc_postproc.xml", self.testresultspath, self.expectedoutputsspath)
        # Check if there are no tiles
        files = [f for f in os.listdir(os.getenv("ADAGUC_TMP")) if f.endswith("tile.nc")]
        assert len(files) == 0
        update_db(env)
        # Check if there are three tiles
        files = [f for f in os.listdir(os.getenv("ADAGUC_TMP")) if f.endswith("tile.nc")]
        assert len(files) == 3
        run_adaguc_and_compare_image(
            env,
            "test_tiling_satcomp_nc.png",
            "DATASET=adaguc.tests.tiling_satcomp_nc_postproc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=satcomp_msg_scat_nc_testfile&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=-2323337.035959122,5916248.397129867,-850102.4238202632,7354587.7408834975&STYLES=satcomp_msg_scat_nc_testfile%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&&time=2024-10-24T06%3A45%3A00Z&0.7050312129841378",
        )

    def test_tiling_geos_getpointvalue_timeseries(self):
        """
        GetPointValue on a tiled geostationary layer with more time steps than maxtilesinimage="2". Every cell holds
        time step * 1000000 + row * 1000 + column, the location is the centre of the cell at row 120, column 75.

        - The tile at the location is read. It used to be the tile at x=0, y=0 of the projection.
        - The time series is not cut off after maxtilesinimage tiles.
        - A layer with a style that takes its minimum and maximum from the data can be tiled. This used to crash.
        - Tiles are made for the cells of the source grid only: 16, 4 and 1 tiles per time step, and no row of empty tiles.
        """
        clean_temp_dir()
        env = make_adaguc_env("adaguc.tests.tiled_geos.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        tiles = [f for f in os.listdir(os.path.join(os.getenv("ADAGUC_TMP"), "tiled_geos")) if f.endswith("tile.nc")]
        assert len(tiles) == 3 * (16 + 4 + 1)

        for layer in ("cell", "cell_untiled"):
            with self.subTest(layer=layer):
                status, data, _ = AdagucTestTools().runADAGUCServer(
                    f"DATASET=adaguc.tests.tiled_geos&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetPointValue&LAYERS={layer}&QUERY_LAYERS={layer}"
                    "&CRS=EPSG%3A4326&INFO_FORMAT=application/json&X=-0.922037533931266&Y=41.54027040506674&time=2026-01-01T12:00:00Z/2026-01-01T12:20:00Z",
                    env=env,
                )
                self.assertEqual(status, 0)
                values = {time: float(value) for time, value in json.loads(data)[0]["data"].items()}
                self.assertEqual(values, {"2026-01-01T12:00:00Z": 120075, "2026-01-01T12:10:00Z": 1120075, "2026-01-01T12:20:00Z": 2120075})

    def test_tiling_layer_metadata_is_the_source_grid_with_tiles_next_to_the_source(self):
        """
        With tiles next to their source file, the files found by a rescan include the tiles. The layer metadata used to
        describe the first file found in the directory, which is mostly a tile: the EDR collection then had the extent
        of one tile. It must be the grid of the source file, the same as for the layer without tiles.
        """
        clean_temp_dir()
        env = make_adaguc_env("adaguc.tests.tiled_geos_next_to_source.xml", self.testresultspath, self.expectedoutputsspath)
        directory = os.path.join(os.getenv("ADAGUC_TMP"), "tiles_next_to_source")
        os.makedirs(directory)
        shutil.copy(os.path.join(ADAGUC_PATH, "data/datasets/tiled_geos/tiled_geos_202601011200.nc"), directory)

        # The first scan makes the tiles, the second one finds them next to the source
        update_db(env, force_update=True)
        tiles = [f for f in os.listdir(directory) if f.endswith("tile.nc")]
        assert len(tiles) == 16 + 4 + 1
        update_db(env, force_update=True)

        status, data, _ = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.tiled_geos_next_to_source&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMetadata&FORMAT=application/json",
            env=env,
        )
        self.assertEqual(status, 0)
        layers = json.loads(data)["adaguc.tests.tiled_geos_next_to_source"]
        tiled = layers["cell"]["layer"]["gridspec"]
        self.assertEqual((tiled["width"], tiled["height"]), (200, 200))
        self.assertEqual(tiled, layers["cell_untiled"]["layer"]["gridspec"])
