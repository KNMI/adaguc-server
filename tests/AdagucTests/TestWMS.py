# pylint: disable=invalid-name,missing-function-docstring
"""
This class contains tests to test the adaguc-server binary executable file. This is similar to black box testing, it tests the behaviour of the server software. It configures the server and checks if the response is OK.
"""

import os
import os.path
import unittest
import json
import re
import urllib.parse
import datetime
import netCDF4
from adaguc.AdagucTestTools import AdagucTestTools
from lxml import etree, objectify
from conftest import (
    clean_postgres,
    make_adaguc_env,
    run_adaguc_and_compare_getcapabilities,
    run_adaguc_and_compare_image,
    update_db,
)

ADAGUC_PATH = os.environ["ADAGUC_PATH"]


class TestWMS(unittest.TestCase):
    """
    TestWMS class to thest Web Map Service behaviour of adaguc-server.
    """

    testresultspath = "testresults/TestWMS/"
    expectedoutputsspath = "expectedoutputs/TestWMS/"
    env = {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"}

    AdagucTestTools().mkdir_p(testresultspath)

    def test_GetTrajectory_requires_json(self):
        query = "source=testdata.nc&SERVICE=WMS&REQUEST=GetTrajectory&QUERY_LAYERS=testdata&COORDS=invalid"
        for suffix in ("", "&INFO_FORMAT=text/html", "&INFO_FORMAT=text/plain"):
            with self.subTest(format=suffix):
                status, data, _ = AdagucTestTools().runADAGUCServer(query + suffix, env=self.env, showLogOnError=False)
                self.assertEqual(status, 422)
                self.assertIn(b"GetTrajectory requires INFO_FORMAT=application/json", data)

    def test_GetTrajectory_unsupported_grid(self):
        query = (
            "source=example_file_irregular_1Dlat1Dlon_grid.nc&SERVICE=WMS&REQUEST=GetTrajectory"
            "&CRS=EPSG:4326&QUERY_LAYERS=data_var_1&INFO_FORMAT=application/json&COORDS=-5,50,5,50"
        )
        status, data, _ = AdagucTestTools().runADAGUCServer(query, env=self.env, showLogOnError=False)
        self.assertEqual(status, 422)
        self.assertIn(b"Trajectory requires a regular grid with one source variable per layer", data)

    def test_WMSGetCapabilities_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetCapabilities_testdatanc.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer("source=testdata.nc&SERVICE=WMS&request=getcapabilities", env=self.env)
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSMissingRequestParameter(self):
        # Regression test: a missing REQUEST parameter must produce a proper WMS
        # ServiceExceptionReport (with headers and a body), not an empty response.
        AdagucTestTools().cleanTempDir()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer("source=testdata.nc&SERVICE=WMS", env=self.env, showLogOnError=False)
        self.assertEqual(status, 422)
        self.assertIn(b"<ServiceExceptionReport", data)
        self.assertIn(b"WMS request parameter is missing. Please use for example GetCapabilities or GetMap.", data)

    def test_WMSInvalidRequestParameter(self):
        # Regression test: an unrecognised REQUEST value must also produce a proper
        # WMS ServiceExceptionReport, not an empty response.
        AdagucTestTools().cleanTempDir()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&REQUEST=BogusRequest", env=self.env, showLogOnError=False
        )
        self.assertEqual(status, 422)
        self.assertIn(b"<ServiceExceptionReport", data)
        self.assertIn(b"ADAGUC Server: Parameter REQUEST invalid", data)

    # Before version 8.0.0 (PR #731, https://github.com/KNMI/adaguc-server/pull/731),
    # CServerParams::checkBBOXXYOrder hardcoded exactly three CRSs as flipped for WMS 1.3.0 BBOX
    # order (y,x instead of x,y): EPSG:4326, EPSG:4258 and CRS:84. That PR replaced the hardcoding
    # with the declarative invertxyforwms130 attribute on <Projection> (see
    # data/config/includes/Projection.include.xml), which kept EPSG:4326/EPSG:4258 flipped (so
    # those two are unaffected by this change) but dropped CRS:84 from the flipped set and newly
    # flipped EPSG:32661 (that PR's own purpose). EPSG:3035 was flipped later still, in a separate
    # change. Maps each CRS this dataset is relevant for to whether it should come out *swapped*
    # between the regular and the orgprojv1-reverted dataset (True), or identical because its
    # behaviour never changed (False).
    ORGPROJV1_RELEVANT_CRS_SWAPPED = {
        "EPSG:4326": False,
        "EPSG:4258": False,
        "CRS:84": True,
        "EPSG:32661": True,
        "EPSG:3035": True,
    }

    def test_WMSGetCapabilities_arcus_uwcw_orgprojv1_bbox_axis_order_reverted(self):
        """
        adaguc.tests.arcus_uwcw.orgprojv1.xml includes adaguc.tests.arcus_uwcw.xml and overrides
        CRS:84, EPSG:32661 and EPSG:3035 back to their pre-8.0.0 invertxyforwms130 behaviour (see
        ORGPROJV1_RELEVANT_CRS_SWAPPED above and the comment in that dataset file) - EPSG:4326 and
        EPSG:4258 need no override, since their behaviour never changed. For each of those five
        CRSs, this checks the reverted dataset's BoundingBox for a layer against the regular
        (unreverted) dataset's BoundingBox for that same layer: swapped where pre-8.0.0 behaviour
        differs from current behaviour, identical where it doesn't.
        """

        def bbox_for_layer(root, layer_name, crs):
            for layer in root.findall(".//Layer"):
                name = layer.find("Name")
                if name is not None and name.text == layer_name:
                    for bbox in layer.findall("BoundingBox"):
                        if bbox.attrib["CRS"] == crs:
                            return {k: float(v) for k, v in bbox.attrib.items() if k != "CRS"}
            raise AssertionError(f"No {crs} BoundingBox found for layer '{layer_name}'")

        # The regular dataset: current (post-8.0.0) axis-order-enforced behaviour. Forces a fresh
        # --updatedb (rather than relying on the DATASETS_LOADED cache) immediately before the
        # request, since this layer's DB-cached metadata can otherwise go stale by the time this
        # test runs, deep into a large suite run, and report "no files found" for it.
        regular_env = make_adaguc_env("adaguc.tests.arcus_uwcw.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(regular_env, force_update=True)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.tests.arcus_uwcw&SERVICE=WMS&request=getcapabilities",
            env=regular_env,
        )
        self.assertEqual(status, 0)
        regular_root = objectify.fromstring(re.sub(rb' xmlns="[^"]+"', b"", data, count=1))

        # The reverted dataset, snapshot-tested like any other GetCapabilities response.
        env = make_adaguc_env("adaguc.tests.arcus_uwcw.orgprojv1.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env, force_update=True)
        filename = "test_WMSGetCapabilities_arcus_uwcw_orgprojv1.xml"
        run_adaguc_and_compare_getcapabilities(
            env,
            filename,
            "dataset=adaguc.tests.arcus_uwcw.orgprojv1&SERVICE=WMS&request=getcapabilities",
        )
        reverted_data = AdagucTestTools().readfromfile(self.testresultspath + filename)
        reverted_root = objectify.fromstring(re.sub(rb' xmlns="[^"]+"', b"", reverted_data, count=1))

        for crs, expect_swapped in self.ORGPROJV1_RELEVANT_CRS_SWAPPED.items():
            regular_bbox = bbox_for_layer(regular_root, "air_temperature_hagl", crs)
            reverted_bbox = bbox_for_layer(reverted_root, "air_temperature_hagl", crs)
            if expect_swapped:
                self.assertEqual(reverted_bbox["minx"], regular_bbox["miny"], f"{crs} minx")
                self.assertEqual(reverted_bbox["miny"], regular_bbox["minx"], f"{crs} miny")
                self.assertEqual(reverted_bbox["maxx"], regular_bbox["maxy"], f"{crs} maxx")
                self.assertEqual(reverted_bbox["maxy"], regular_bbox["maxx"], f"{crs} maxy")
            else:
                self.assertEqual(reverted_bbox, regular_bbox, f"{crs} should be unchanged")

    def test_WMSGetMap_testdatanc_stylesheet_with_encoded_ampersand(self):
        """
        An encoded STYLESHEET value must stay one parameter: its %26WIDTH%3D1 must not override WIDTH.
        """
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testdatanc.png"
        # Encoded '<Legend name="t">\n&amp;WIDTH=1</Legend>', a legend no style uses
        stylesheet = "%3CLegend%20name%3D%22t%22%3E%0A%26amp%3BWIDTH%3D1%3C%2FLegend%3E"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&STYLESHEET="
            + stylesheet,
            env={**self.env, "ADAGUC_STYLESHEET_ENABLE": "TRUE"},
        )
        actual = "test_WMSGetMap_testdatanc_stylesheet_with_encoded_ampersand.png"
        AdagucTestTools().writetofile(self.testresultspath + actual, data)
        self.assertEqual(status, 0)
        # Must be the same image as without the STYLESHEET parameter
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + actual))

    def test_WMSGetMap_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))
        self.assertTrue(AdagucTestTools().compareFileSizes(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_webp_small_odd_size(self):
        """WebP output for an image with an odd width and height. compareImage also checks the WebP chunks, compareFileSizes the compression."""
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testdatanc_webp_small_odd_size.webp"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=255&HEIGHT=101&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/webp&TRANSPARENT=TRUE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))
        self.assertTrue(AdagucTestTools().compareFileSizes(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_withplus(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testdatanc_plus.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata%2B001.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_geos(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testgeosnc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testgeos.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ct&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=40,-3,45,3&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)

        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_autoheight(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_testdatanc.png_autoheight.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&service=WMS&request=getmap&format=image/png&layers=testdata&width=256&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&showlegend=true&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMap_Report_env(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_Report_env"
        reportfilename = "./env_checker_report.txt"
        self.env["ADAGUC_CHECKER_FILE"] = reportfilename
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(os.path.exists(reportfilename))
        self.env.pop("ADAGUC_CHECKER_FILE", None)
        if os.path.exists(reportfilename):
            os.remove(reportfilename)

    def test_WMSGetMap_testdatanc_customprojectionstring(self):
        AdagucTestTools().cleanTempDir()

        # https://geoservices.knmi.nl/cgi-bin/RADNL_OPER_R___25PCPRR_L3.cgi?SERVICE=WMS&REQUEST=GETMAP&VERSION=1.1.1&SRS%3DPROJ4%3A%2Bproj%3Dstere%20%2Bx_0%3D0%20%2By_0%3D0%20%2Blat_ts%3D60%20%2Blon_0%3D0%20%2Blat_0%3D90%20%2Ba%3D6378140%20%2Bb%3D6356750%20%2Bunits%3Dm&FORMAT=image/png&TRANSPARENT=true&WIDTH=750&HEIGHT=660&BBOX=100000,-4250000,600000,-3810000&LAYERS=RADNL_OPER_R___25PCPRR_L3_KNMI&TIME=2018-03-12T12:40:00

        filename = "test_WMSGetMap_testdatanc_customprojectionstring.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=%2Bproj%3Dstere%20%2Bx_0%3D0%20%2By_0%3D0%20%2Blat_ts%3D60%20%2Blon_0%3D0%20%2Blat_0%3D90%20%2Ba%3D6378140%20%2Bb%3D6356750%20%2Bunits%3Dm&BBOX=100000,-4250000,600000,-3810000&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_testdatanc_customprojectionstring_proj4namespace(self):
        AdagucTestTools().cleanTempDir()

        filename = "test_WMSGetMap_testdatanc_customprojectionstring_proj4namespace.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=PROJ4%3A%2Bproj%3Dstere%20%2Bx_0%3D0%20%2By_0%3D0%20%2Blat_ts%3D60%20%2Blon_0%3D0%20%2Blat_0%3D90%20%2Ba%3D6378140%20%2Bb%3D6356750%20%2Bunits%3Dm&BBOX=100000,-4250000,600000,-3810000&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetCapabilitiesGetMap_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetCapabilitiesGetMap_testdatanc_WMSGetCapabilities_testdatanc.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer("source=testdata.nc&SERVICE=WMS&request=getcapabilities", env=self.env)
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))
        filename = "test_WMSGetCapabilitiesGetMap_testdatanc.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMapGetCapabilities_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapGetCapabilities_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))
        filename = "test_WMSGetMapGetCapabilities_testdatanc_WMSGetCapabilities_testdatanc.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer("source=testdata.nc&SERVICE=WMS&request=getcapabilities", env=self.env)
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetMap_getmap_3dims_singlefile(self):
        dims = {
            "time": {
                "vartype": "d",
                "units": "seconds since 1970-01-01 00:00:00",
                "standard_name": "time",
                "values": [
                    "2017-01-01T00:00:00Z",
                    "2017-01-01T00:05:00Z",
                    "2017-01-01T00:10:00Z",
                ],
                "wmsname": "time",
            },
            "elevation": {
                "vartype": "d",
                "units": "meters",
                "standard_name": "height",
                "values": [7000, 8000, 9000],
                "wmsname": "elevation",
            },
            "member": {
                "vartype": str,
                "units": "member number",
                "standard_name": "member",
                "values": ["member5", "member4"],
                "wmsname": "DIM_member",
            },
        }

        AdagucTestTools().cleanTempDir()

        def Recurse(dims, number, l):
            for value in range(len(dims[list(dims.keys())[number - 1]]["values"])):
                l[number - 1] = value
                if number > 1:
                    Recurse(dims, number - 1, l)
                else:
                    kvps = ""
                    for i in reversed(range(len(l))):
                        key = dims[list(dims)[i]]["wmsname"]
                        value = (dims[list(dims)[i]]["values"])[l[i]]
                        kvps += "&" + key + "=" + str(value)
                    # print("Checking dims" + kvps)
                    filename = "test_WMSGetMap_getmap_3dims_" + kvps + ".png"
                    filename = filename.replace("&", "_").replace(":", "_").replace("=", "_")
                    # print filename
                    url = "source=netcdf_5dims%2Fnetcdf_5dims_seq1%2Fnc_5D_20170101000000-20170101001000.nc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&"
                    url += kvps
                    # pylint: disable=unused-variable
                    status, data, headers = AdagucTestTools().runADAGUCServer(url, env=self.env)
                    AdagucTestTools().writetofile(self.testresultspath + filename, data)
                    self.assertEqual(status, 0)
                    self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

        l = []

        # pylint: disable=unused-variable
        for i in range(len(dims)):
            l.append(0)
        Recurse(dims, len(dims), l)

    def test_WMSCMDUpdateDBNoConfig(self):
        AdagucTestTools().cleanTempDir()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb"], env=self.env, isCGI=False, showLogOnError=False)
        self.assertEqual(status, 1)

    def test_WMSCMDUpdateDB(self):
        AdagucTestTools().cleanTempDir()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.timeseries.xml",
            ],
            isCGI=False,
            showLogOnError=False,
        )
        self.assertEqual(status, 0)

        filename = "test_WMSCMDUpdateDB_WMSGetCapabilities_timeseries_twofiles.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.timeseries.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSCMDUpdateDBTailPath(self):
        AdagucTestTools().cleanTempDir()
        clean_postgres()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.timeseries.xml",
                "--tailpath",
                "netcdf_5dims_seq1",
            ],
            isCGI=False,
            showLogOnError=False,
        )
        self.assertEqual(status, 0)

        filename = "test_WMSCMDUpdateDBTailPath_WMSGetCapabilities_timeseries_tailpath_netcdf_5dims_seq1.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.timeseries.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.timeseries.xml",
                "--tailpath",
                "netcdf_5dims_seq2",
            ],
            isCGI=False,
            showLogOnError=False,
        )
        self.assertEqual(status, 0)

        filename = "test_WMSCMDUpdateDBTailPath_WMSGetCapabilities_timeseries_tailpath_netcdf_5dims_seq1_and_seq2.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.timeseries.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSCMDUpdateDBPath(self):
        AdagucTestTools().cleanTempDir()
        clean_postgres()
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.timeseries.xml",
                "--path",
                ADAGUC_PATH + "/data/datasets/netcdf_5dims/netcdf_5dims_seq1/nc_5D_20170101000000-20170101001000.nc",
            ],
            isCGI=False,
            showLogOnError=False,
            showLog=False,
        )
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_timeseries_path_netcdf_5dims_seq1.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.timeseries.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.timeseries.xml",
                "--path",
                ADAGUC_PATH + "/data/datasets/netcdf_5dims/netcdf_5dims_seq2/nc_5D_20170101001500-20170101002500.nc",
            ],
            isCGI=False,
            showLogOnError=False,
        )
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_timeseries_path_netcdf_5dims_seq2.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.timeseries.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetFeatureInfo_forecastreferencetime_texthtml(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetFeatureInfo_forecastreferencetime.html"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=forecast_reference_time%2FHARM_N25_20171215090000_dimx16_dimy16_dimtime49_dimforecastreferencetime1_varairtemperatureat2m.nc&SERVICE=WMS&REQUEST=GetFeatureInfo&VERSION=1.3.0&LAYERS=air_temperature__at_2m&QUERY_LAYERS=air_temperature__at_2m&CRS=EPSG%3A4326&BBOX=49.55171074378079,1.4162628389784275,54.80328142582087,9.526486675156528&WIDTH=1515&HEIGHT=981&I=832&J=484&INFO_FORMAT=text/html&STYLES=&&time=2017-12-17T09%3A00%3A00Z&DIM_reference_time=2017-12-15T09%3A00%3A00Z",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertEqual(
            data,
            AdagucTestTools().readfromfile(self.expectedoutputsspath + filename),
        )
        filename = "test_WMSGetFeatureInfo_forecastreferencetime_texthtml_TestDataGetCapabilities.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer("source=testdata.nc&SERVICE=WMS&request=getcapabilities", env=self.env)
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetFeatureInfo_timerange_text_matches_json(self):
        # Text formats read one cell per time step. Before the fix, only the first step had a value and the others were "nodata".
        AdagucTestTools().cleanTempDir()
        query = (
            "source=forecast_reference_time%2FHARM_N25_20171215090000_dimx16_dimy16_dimtime49_dimforecastreferencetime1_varairtemperatureat2m.nc"
            "&SERVICE=WMS&REQUEST=GetFeatureInfo&VERSION=1.3.0&LAYERS=air_temperature__at_2m&QUERY_LAYERS=air_temperature__at_2m&CRS=EPSG%3A4326"
            "&BBOX=49.55171074378079,1.4162628389784275,54.80328142582087,9.526486675156528&WIDTH=1515&HEIGHT=981&I=832&J=484&STYLES="
            "&time=2017-12-15T10%3A00%3A00Z/2017-12-15T13%3A00%3A00Z&DIM_reference_time=2017-12-15T09%3A00%3A00Z&INFO_FORMAT="
        )
        status, data, _ = AdagucTestTools().runADAGUCServer(query + "application/json", env=self.env)
        self.assertEqual(status, 0)
        json_values = list(json.loads(data)[0]["data"]["2017-12-15T09:00:00Z"].values())
        self.assertEqual(len(json_values), 4)

        for info_format, extension in (("text/plain", "txt"), ("text/html", "html")):
            with self.subTest(info_format=info_format):
                filename = f"test_WMSGetFeatureInfo_timerange.{extension}"
                status, data, _ = AdagucTestTools().runADAGUCServer(query + info_format, env=self.env)
                AdagucTestTools().writetofile(self.testresultspath + filename, data)
                self.assertEqual(status, 0)
                text = data.decode()
                self.assertNotIn("nodata", text)
                # One row per time step, in time order, with the values of the JSON output (text/html rounds to 2 decimals)
                if info_format == "text/plain":
                    row_values = re.findall(r"air_temperature__at_2m ([-\d.]+) K", text)
                    expected_values = json_values
                else:
                    row_values = re.findall(r"<b>([-\d.]+)</b>", text)
                    expected_values = [f"{float(value):.2f}" for value in json_values]
                self.assertEqual(row_values, expected_values)
                self.assertEqual(data, AdagucTestTools().readfromfile(self.expectedoutputsspath + filename))

    # Helpers and constants for the GetPointValue JSON tests below.
    #
    # testdata_packed_fillvalue.nc has one packed variable "packed" (int16, scale_factor 0.1, _FillValue -9999) on 3 levels.
    # Two of its cells, as (lon, lat):
    FILLVALUE_CELL = ("3.5", "52.5")  # the fill value on all 3 levels
    DATA_CELL = ("4.5", "52.5")  # column 4, row 2: the values 2.4, 12.4 and 22.4 on the 3 levels

    @staticmethod
    def xy(cell):
        """The X and Y parameters of GetPointValue for a (lon, lat) cell; with CRS=EPSG:4326, X is the longitude."""
        lon, lat = cell
        return f"&X={lon}&Y={lat}"

    @staticmethod
    def get_point_value_json(query, env):
        """Run a GetPointValue request with INFO_FORMAT=application/json and return the parsed result list."""
        status, data, _ = AdagucTestTools().runADAGUCServer(
            query + "&SERVICE=WMS&REQUEST=GetPointValue&VERSION=1.3.0&CRS=EPSG:4326&INFO_FORMAT=application/json", env=env
        )
        assert status == 0
        return json.loads(data)

    @staticmethod
    def values_of(result):
        """All values in the "data" of one JSON result. "data" is nested per dimension, e.g. {reference_time: {time: value}}."""
        values = [result["data"]]
        while isinstance(values[0], dict):
            values = [value for nested in values for value in nested.values()]
        return values

    def test_WMSGetPointValue_two_variables_json(self):
        """
        Bug: for a layer with two variables, the results of the first variable were not cleared before the second one. With
        enough time steps (std::sort is not stable) the second variable then showed values of the first.

        Test: ask the two-variable layer for all 60 time steps, and compare the result of each variable with the same request on
        a layer that has only that variable (source=, one layer per variable, so nothing to mix up).
        """
        AdagucTestTools().cleanTempDir()
        env = make_adaguc_env("adaguc.tests.getpointvalue_json.xml")
        update_db(env)
        point = "&X=5.15&Y=52.67&time=*"

        results = self.get_point_value_json("DATASET=adaguc.tests.getpointvalue_json&QUERY_LAYERS=xy-wind" + point, env)
        self.assertEqual([result["variablename"] for result in results], ["x-wind-hagl", "y-wind-hagl"])

        for result in results:
            variable = result["variablename"]
            with self.subTest(variable=variable):
                self.assertEqual(len(self.values_of(result)), 60)
                (alone,) = self.get_point_value_json(
                    f"source=wcs_processed_8x7_uwcw_ha43_dini_5p5km_wind-speed-xy_20240905T00.nc&QUERY_LAYERS={variable}" + point, self.env
                )
                self.assertEqual(result["data"], alone["data"])

    def test_WMSGetPointValue_packed_fillvalue_post_processing_json(self):
        """
        Bug: post-processing that changes the values (a unit conversion, Beaufort) compared the unpacked data with the packed
        nodata value. A fill cell was therefore converted as if it were data (for example -999.9 + 10 = -989.9), and not
        reported as nodata.

        Test: two layers on the packed variable, one with ax+b (+10) and one with Beaufort. The fill cell must be nodata on all
        levels, the data cell must have the converted values.
        """
        AdagucTestTools().cleanTempDir()
        env = make_adaguc_env("adaguc.tests.getpointvalue_json.xml")
        update_db(env)
        source = netCDF4.Dataset(ADAGUC_PATH + "/data/datasets/testdata_packed_fillvalue.nc").variables["packed"][:]
        self.assertEqual([round(float(value), 6) for value in source[:, 2, 4]], [2.4, 12.4, 22.4])

        expected_data_cell_values = {
            "packed-plus-ten": ["12.400000", "22.400000", "32.400000"],  # 2.4, 12.4 and 22.4, plus 10
            "packed-beaufort": ["2.000000", "6.000000", "9.000000"],  # 2.4, 12.4 and 22.4 m s-1 in Beaufort
        }
        for layer, expected_values in expected_data_cell_values.items():
            for cell, expected in ((self.FILLVALUE_CELL, ["nodata"] * 3), (self.DATA_CELL, expected_values)):
                with self.subTest(layer=layer, cell=cell):
                    (result,) = self.get_point_value_json(
                        f"DATASET=adaguc.tests.getpointvalue_json&QUERY_LAYERS={layer}{self.xy(cell)}&elevation=1/3", env
                    )
                    self.assertEqual(self.values_of(result), expected)

    def test_WMSGetPointValue_packed_fillvalue_json_matches_text(self):
        """
        Bug: the JSON path unpacks the data (scale_factor), but compared it with the packed nodata value, so a fill cell gave
        the unpacked fill value (-999.9) instead of nodata. Reading the same variable again (non-consecutive levels "1,3"
        make two reads) also unpacked the _FillValue attribute again.

        Test: text/plain reads the values through another code path, which was correct. Ask text/plain one level at a time as
        the reference, then check that JSON gives the same, for consecutive (1/3) and non-consecutive (1,3) levels.
        """
        AdagucTestTools().cleanTempDir()
        layer = "source=testdata_packed_fillvalue.nc&QUERY_LAYERS=packed"
        for cell, expect_nodata in ((self.FILLVALUE_CELL, True), (self.DATA_CELL, False)):
            point = self.xy(cell)

            # Reference: text/plain, one request per level. A text row looks like "    packed 2.400000 m s-1" or "    packed nodata".
            text_values = {}
            for level in ("1", "2", "3"):
                status, data, _ = AdagucTestTools().runADAGUCServer(
                    layer
                    + point
                    + f"&SERVICE=WMS&REQUEST=GetPointValue&VERSION=1.3.0&CRS=EPSG:4326&INFO_FORMAT=text/plain&elevation={level}",
                    env=self.env,
                )
                self.assertEqual(status, 0)
                (text_values[level],) = re.findall(r"^\s+-?\s*packed (nodata|[-\d.]+)", data.decode(), re.MULTILINE)
            self.assertEqual(all(value == "nodata" for value in text_values.values()), expect_nodata)

            # JSON gives a value per level: {"1": "2.400000", "2": ...}
            for elevation, levels in (("1/3", ["1", "2", "3"]), ("1,3", ["1", "3"])):
                with self.subTest(cell=cell, elevation=elevation):
                    (result,) = self.get_point_value_json(layer + point + f"&elevation={elevation}", self.env)
                    self.assertEqual(result["data"], {level: text_values[level] for level in levels})

    def test_WMSGetFeatureInfo_two_layers(self):
        # GetFeatureInfo on two layers in one request gives one result per layer, in the order of QUERY_LAYERS.
        AdagucTestTools().cleanTempDir()
        layers = ["air-temperature", "wind-from-direction"]
        # Pixel I=25, J=15 of this 50x50 image is in the source cell x=5.5, y=53.5 (column 2, row 3)
        source = netCDF4.Dataset(ADAGUC_PATH + "/data/datasets/convert_units/convert_units_data.nc")
        expected_values = [float(source.variables[layer][2, 3, 2]) for layer in layers]
        self.assertNotEqual(expected_values[0], expected_values[1])
        query = (
            "source=convert_units%2Fconvert_units_data.nc&SERVICE=WMS&REQUEST=GetFeatureInfo&VERSION=1.3.0"
            f"&LAYERS={','.join(layers)}&QUERY_LAYERS={','.join(layers)}&CRS=EPSG%3A4326&BBOX=50,3,55,8&WIDTH=50&HEIGHT=50&I=25&J=15"
            "&STYLES=&time=2026-02-13T02%3A00%3A00Z&INFO_FORMAT="
        )

        status, data, _ = AdagucTestTools().runADAGUCServer(query + "application/json", env=self.env)
        self.assertEqual(status, 0)
        results = json.loads(data)
        self.assertEqual([result["layername"] for result in results], layers)
        for result, expected_value in zip(results, expected_values):
            (value,) = result["data"]["2026-02-13T00:00:00Z"].values()
            self.assertAlmostEqual(float(value), expected_value, places=5)

        for info_format, extension in (("text/plain", "txt"), ("text/html", "html")):
            with self.subTest(info_format=info_format):
                filename = f"test_WMSGetFeatureInfo_two_layers.{extension}"
                status, data, _ = AdagucTestTools().runADAGUCServer(query + info_format, env=self.env)
                AdagucTestTools().writetofile(self.testresultspath + filename, data)
                self.assertEqual(status, 0)
                text = data.decode()
                self.assertLess(text.index(layers[0]), text.index(layers[1]))
                self.assertEqual(data, AdagucTestTools().readfromfile(self.expectedoutputsspath + filename))

    def test_WMS_exception_formats(self):
        # The format of an error follows VERSION and EXCEPTIONS. The exit status is the HTTP status (404 for an unknown layer).
        AdagucTestTools().cleanTempDir()
        query = "source=testdata.nc&SERVICE=WMS&REQUEST=GetMap&LAYERS=doesnotexist&STYLES=&WIDTH=100&HEIGHT=100&FORMAT=image/png&"
        cases = [
            ("test_WMS_exception_1_1_1.xml", "VERSION=1.1.1&SRS=EPSG:4326&BBOX=0,50,10,55", "text/xml"),
            ("test_WMS_exception_1_3_0.xml", "VERSION=1.3.0&CRS=EPSG:4326&BBOX=50,0,55,10", "text/xml"),
            ("test_WMS_exception_blank_1_3_0.png", "VERSION=1.3.0&CRS=EPSG:4326&BBOX=50,0,55,10&EXCEPTIONS=BLANK", "image/png"),
            (
                "test_WMS_exception_blank_1_1_1.png",
                "VERSION=1.1.1&SRS=EPSG:4326&BBOX=0,50,10,55&EXCEPTIONS=application/vnd.ogc.se_blank",
                "image/png",
            ),
        ]
        for filename, parameters, content_type in cases:
            with self.subTest(filename=filename):
                status, data, headers = AdagucTestTools().runADAGUCServer(query + parameters, env=self.env, showLogOnError=False)
                AdagucTestTools().writetofile(self.testresultspath + filename, data)
                self.assertEqual(status, 404)
                self.assertIn(f"Content-Type:{content_type}", headers)
                if content_type == "text/xml":
                    self.assertEqual(data, AdagucTestTools().readfromfile(self.expectedoutputsspath + filename))
                else:
                    self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_Report_nounits(self):
        AdagucTestTools().cleanTempDir()
        if os.path.exists(os.environ["ADAGUC_LOGFILE"]):
            os.remove(os.environ["ADAGUC_LOGFILE"])
        filename = "test_WMSGetMap_Report_nounits"
        reportfilename = "./nounits_checker_report.txt"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/testdata_report_nounits.nc&service=WMS&request=GetMap&version=1.3.0&layers=sow_a1&crs=EPSG%3A4326&bbox=47.80599631376197%2C1.4162628389784275%2C56.548995855839685%2C9.526486675156528&width=863&height=981&format=image%2Fpng&info_format=application%2Fjson&time=1000-01-01T00%3A00%3A00Z%2F3000-01-01T00%3A00%3A00Z&dim_reference_time=2017-12-15T09%3A00%3A00Z",
            env=self.env,
            args=[f"--report={reportfilename}"],
            isCGI=False,
            showLogOnError=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 404)
        self.assertTrue(os.path.exists(reportfilename))
        self.assertTrue(os.path.exists(os.environ["ADAGUC_LOGFILE"]))

        reportfile = open(reportfilename, "r", encoding="UTF-8")
        report = json.load(reportfile)
        reportfile.close()
        os.remove(reportfilename)
        self.assertTrue("messages" in report)
        # add more errors to this list if we expect more.
        expectedErrors = ["No time units found for variable time"]
        foundErrors = []
        # self.assertIsNone("TODO: test if error messages end up in normale log file as well as report.")
        for message in report["messages"]:
            self.assertTrue("category" in message)
            self.assertTrue("documentationLink" in message)
            self.assertTrue("message" in message)
            self.assertTrue("severity" in message)
            if message["severity"] == "ERROR":
                foundErrors.append(message["message"])
                self.assertIn(message["message"], expectedErrors)
        self.assertEqual(len(expectedErrors), len(foundErrors))

        expectedErrors.append("WMS GetMap Request failed")
        foundErrors = []
        with open(os.environ["ADAGUC_LOGFILE"], encoding="UTF-8") as logfile:
            for line in logfile.readlines():
                if "E:" in line:
                    for error in expectedErrors:
                        if error in line:
                            foundErrors.append(error)
        logfile.close()
        self.assertEqual(len(expectedErrors), len(foundErrors))

    def test_WMSGetMap_NoReport_nounits(self):
        AdagucTestTools().cleanTempDir()
        if os.path.exists(os.environ["ADAGUC_LOGFILE"]):
            os.remove(os.environ["ADAGUC_LOGFILE"])
        filename = "test_WMSGetMap_Report_nounits"

        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/testdata_report_nounits.nc&service=WMS&request=GetMap&version=1.3.0&layers=sow_a1&crs=EPSG%3A4326&bbox=47.80599631376197%2C1.4162628389784275%2C56.548995855839685%2C9.526486675156528&width=863&height=981&format=image%2Fpng&info_format=application%2Fjson&time=1000-01-01T00%3A00%3A00Z%2F3000-01-01T00%3A00%3A00Z&dim_reference_time=2017-12-15T09%3A00%3A00Z",
            env=self.env,
            isCGI=False,
            showLogOnError=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 404)
        self.assertTrue(os.path.exists(os.environ["ADAGUC_LOGFILE"]))

        expectedErrors = [
            "No time units found for variable time",
            "Exception in DBLoopFiles",
            "Exception in setDimValuesForDataSource for layer sow_a1 with ServiceExceptionType=InvalidDimensionValue",
            "WMS GetMap Request failed",
        ]
        foundErrors = []
        with open(os.environ["ADAGUC_LOGFILE"], encoding="UTF-8") as logfile:
            for line in logfile.readlines():
                if "E:" in line:
                    for error in expectedErrors:
                        if error in line:
                            foundErrors.append(error)
        logfile.close()
        self.assertEqual(len(expectedErrors), len(foundErrors))

    def test_WMSGetMap_worldmap_latlon_PNGFile_withoutinfofile(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_worldmap_latlon_PNGFile_withoutinfofile.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=worldmap_latlon.png&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=pngdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=rgba%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_worldmap_mercator_PNGFile_withinfofile(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_worldmap_mercator_PNGFile_withinfofile.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=worldmap_mercator.png&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=pngdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=rgba%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetCapabilities_testdatanc_autostyle(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetCapabilities_testdatanc_autostyle.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )

        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetCapabilities_multidimnc_autostyle(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetCapabilities_multidimnc_autostyle.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=netcdf_5dims/netcdf_5dims_seq1/nc_5D_20170101000000-20170101001000.nc&SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )

        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetCapabilities_multidimncdataset_autostyle(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testmultidimautostyle.xml"
        )
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_multidimncdataset_autostyle.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testmultidimautostyle&SERVICE=WMS&request=getcapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml"},
        )

        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetMapWithShowLegendTrue_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithShowLegendTrue_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=geojsonbaselayer,testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_2&FORMAT=image/png&TRANSPARENT=FALSE&showlegend=true",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapWithManyContourDefinitions_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithManyContourDefinitions_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.manycontours.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_manycontours&FORMAT=image/png&TRANSPARENT=FALSE&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.manycontours.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="geometry",
            )
        )

    def test_WMSGetMapWithGridBoxOutline_testdatanc(self):
        """RenderSettings drawgridboxoutline="true" draws the source grid cell boundaries"""
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithGridBoxOutline_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.manycontours.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_gridboxoutline&FORMAT=image/png&TRANSPARENT=TRUE&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.manycontours.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
            )
        )

    def test_WMSGetMapWithShowLegendFalse_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithShowLegendFalse_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=geojsonbaselayer,testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_2&FORMAT=image/png&TRANSPARENT=FALSE&showlegend=false",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapWithShowLegendNothing_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithShowLegendNothing_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=geojsonbaselayer,testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_2&FORMAT=image/png&TRANSPARENT=FALSE&showlegend=",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
            showLog=False,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapWithShowLegendSecondLayer_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithShowLegendSecondLayer_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=geojsonbaselayer,testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_2&FORMAT=image/png32&TRANSPARENT=FALSE&showlegend=testdata",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapWithShowLegendAllLayers_testdatanc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithShowLegendAllLayers_testdatanc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=geojsonbaselayer,testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=testdata_style_2&FORMAT=image/png&TRANSPARENT=FALSE&showlegend=geojsonbaselayer,testdata",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapRobinsonProjection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year(
        self,
    ):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapRobinsonProjection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/sample_tas_cmip6_ssp585_preIndustrial_warming2_year.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas&WIDTH=600&HEIGHT=300&CRS=EPSG%3A54030&BBOX=-17002000,-8700000,17002000,8700000&STYLES=auto/nearest&FORMAT=image/png32&TRANSPARENT=FALSE",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMapCustomCRSEPSG3412Projection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year(
        self,
    ):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapCustomCRSEPSG3412Projection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/sample_tas_cmip6_ssp585_preIndustrial_warming2_year.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas,geojsonoverlay&&format=image%2Fpng32&crs=%2Bproj%3Dstere+%2Blat_0%3D-90+%2Blat_ts%3D-70+%2Blon_0%3D0+%2Bk%3D1+%2Bx_0%3D0+%2By_0%3D0+%2Ba%3D6378273+%2Bb%3D6356889.449+%2Bunits%3Dm+%2Bno_defs&width=800&height=600&BBOX=-4630165.372231959,-4523993.082972504,5384973.558397711,4717659.691530302&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

    def test_WMSGetMapCustomCRSEPSG3413Projection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year(
        self,
    ):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapCustomCRSEPSG3413Projection_sample_tas_cmip6_ssp585_preIndustrial_warming2_year.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/sample_tas_cmip6_ssp585_preIndustrial_warming2_year.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas,geojsonoverlay&&format=image%2Fpng32&crs=%2Bproj%3Dstere%20%2Blat_0%3D90%20%2Blat_ts%3D70%20%2Blon_0%3D-45%20%2Bk%3D1%20%2Bx_0%3D0%20%2By_0%3D0%20%2Bdatum%3DWGS84%20%2Bunits%3Dm%20%2Bno_defs&width=800&height=600&BBOX=-4630165.372231959,-4523993.082972504,5384973.558397711,4717659.691530302&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

    def test_WMSGetMapRobinsonProjection_ipcc_cmip5_tas_historical_subset_nc(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapRobinsonProjection_ipcc_cmip5_tas_historical_subset.nc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/ipcc_cmip5_tas_historical_subset.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas&WIDTH=600&HEIGHT=300&CRS=EPSG%3A54030&BBOX=-17002000,-8700000,17002000,8700000&STYLES=auto/nearest&FORMAT=image/png32&TRANSPARENT=FALSE",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMapCustomCRSEPSG3412Projection_ipcc_cmip5_tas_historical_subset_nc(
        self,
    ):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapCustomCRSEPSG3412Projection_ipcc_cmip5_tas_historical_subset.nc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/ipcc_cmip5_tas_historical_subset.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas,geojsonoverlay&&format=image%2Fpng32&crs=%2Bproj%3Dstere+%2Blat_0%3D-90+%2Blat_ts%3D-70+%2Blon_0%3D0+%2Bk%3D1+%2Bx_0%3D0+%2By_0%3D0+%2Ba%3D6378273+%2Bb%3D6356889.449+%2Bunits%3Dm+%2Bno_defs&width=800&height=600&BBOX=-4630165.372231959,-4523993.082972504,5384973.558397711,4717659.691530302&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

    def test_WMSGetMapCustomCRSEPSG3413Projection_ipcc_cmip5_tas_historical_subset_nc(
        self,
    ):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapCustomCRSEPSG3413Projection_ipcc_cmip5_tas_historical_subset.nc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test/ipcc_cmip5_tas_historical_subset.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas,geojsonoverlay&&format=image%2Fpng32&crs=%2Bproj%3Dstere%20%2Blat_0%3D90%20%2Blat_ts%3D70%20%2Blon_0%3D-45%20%2Bk%3D1%20%2Bx_0%3D0%20%2By_0%3D0%20%2Bdatum%3DWGS84%20%2Bunits%3Dm%20%2Bno_defs&width=800&height=600&BBOX=-4630165.372231959,-4523993.082972504,5384973.558397711,4717659.691530302&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

    # def test_WMSGetMapCustomCRSClippedRobinsonProjection_ipcc_cmip5_tas_historical_subset_nc(self):
    #     AdagucTestTools().cleanTempDir()
    #     filename="test_WMSGetMapCustomCRSClippedRobinsonProjection_ipcc_cmip5_tas_historical_subset_nc.nc.png"

    #     status,data,headers = AdagucTestTools().runADAGUCServer(args = ['--updatedb', '--config',  ADAGUC_PATH + '/data/config/adaguc.tests.autostyle.xml'], env = self.env, isCGI = False)
    #     self.assertEqual(status, 0)
    #     status,data,headers = AdagucTestTools().runADAGUCServer("source=test/ipcc_cmip5_tas_historical_subset.nc&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tas&format=image%2Fpng32&crs=%2Bproj%3Drobin+%2Blon_0%3D-150+%2Bx_0%3D0+%2By_0%3D0+%2Bellps%3DWGS84+%2Bdatum%3DWGS84+%2Bunits%3Dm+%2Bno_defs&width=800&height=600&BBOX=-17002000,-8700000,17002000,8700000"
    #                                                              , {'ADAGUC_CONFIG': ADAGUC_PATH + '/data/config/adaguc.tests.autostyle.xml'})
    #     AdagucTestTools().writetofile(self.testresultspath + filename,data)
    #     self.assertEqual(status, 0)
    #     self.assertEqual(data, AdagucTestTools().readfromfile(self.expectedoutputsspath + filename))

    def test_WMSGetFeatureInfo_timeseries_KNMIHDF5_json(self):
        AdagucTestTools().cleanTempDir()
        env = {
            "ADAGUC_CONFIG": ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.KNMIHDF5.test.xml"
        }
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.KNMIHDF5.test.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetFeatureInfo_timeseries_KNMIHDF5_json.json"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.KNMIHDF5.test&service=WMS&request=GetFeatureInfo&version=1.3.0&layers=RAD_NL25_PCP_CM&query_layers=RAD_NL25_PCP_CM&crs=EPSG%3A3857&bbox=467411.5837657447%2C5796421.971094566%2C889884.3758374067%2C7834481.671540775&width=199&height=960&i=103&j=501&info_format=application%2Fjson&time=1000-01-01T00%3A00%3A00Z%2F3000-01-01T00%3A00%3A00Z&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertEqual(
            data,
            AdagucTestTools().readfromfile(self.expectedoutputsspath + filename),
        )

    def test_WMSGetMapWithBilinearRendering(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithBilinearRendering_gsie-klimaatatlas2020-ev4-resampled.nc.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=gsie-klimaatatlas2020-ev4-resampled.nc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=interpolatedObs&WIDTH=350&HEIGHT=400&CRS=EPSG%3A3857&BBOX=310273.981651517,6517666.437519898,896694.2006277166,7153301.592131215&STYLES=autobilinear&FORMAT=image/png&TRANSPARENT=TRUE&&time=2020-01-01T00%3A00%3A00Z",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.autostyle.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_GRID(self):
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.KNMIHDF5.test.xml"
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_GRID.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.KNMIHDF5.test&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=RAD_NL25_ETH_NA_GRID&WIDTH=300&HEIGHT=300&CRS=EPSG%3A3857&BBOX=180000,6300000,1000000,7200000&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&time=2020-04-30T13%3A15%3A00Z&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    # FIXME: these tests all use style=auto, they fail without <RenderMethod>point</RenderMethod>
    def test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_TOPS(self):
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.KNMIHDF5.test.xml"
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_TOPS.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.KNMIHDF5.test&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=RAD_NL25_ETH_NA_TOPS&WIDTH=300&HEIGHT=300&CRS=EPSG%3A3857&BBOX=180000,6300000,1000000,7200000&STYLES=auto&FORMAT=image/png&TRANSPARENT=TRUE&time=2020-04-30T13%3A15%3A00Z&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )
        self.assertTrue(AdagucTestTools().compareFileSizes(self.expectedoutputsspath + filename, self.testresultspath + filename))

        filename = "test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_TOPS_MAX_TEXT.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.KNMIHDF5.test&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=RAD_NL25_ETH_NA_TOPS_MAX&WIDTH=300&HEIGHT=300&CRS=EPSG%3A3857&BBOX=180000,6300000,1000000,7200000&STYLES=auto&FORMAT=image/png&TRANSPARENT=TRUE&time=2020-04-30T13%3A15%3A00Z&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

        # Tops Outline
        filename = "test_WMSGetMap_KNMIHDF5_echotops_RAD_NL25_ETH_NA_TOPS_MAX_OUTLINE.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.KNMIHDF5.test&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=RAD_NL25_ETH_NA_TOPS_MAX&WIDTH=300&HEIGHT=300&CRS=EPSG%3A3857&BBOX=180000,6300000,1000000,7200000&STYLES=echotopsmax_outline&FORMAT=image/png&TRANSPARENT=TRUE&time=2020-04-30T13%3A15%3A00Z&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetCapabilities_KMDS_PointNetCDF_pointstylepoint(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testKMDS_PointNetCDF.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_KMDS_PointNetCDF_pointstylepoint.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&request=getcapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetMap_KMDS_PointNetCDF_pointstylepoint(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.testKMDS_PointNetCDF.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_KMDS_PointNetCDF_pointstylepoint.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature&FORMAT=image/png&TRANSPARENT=TRUE",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

        filename = "test_WMSGetMap_KMDS_PointNetCDF_ffdd_windspeed_arrow_barb.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_arrow%2Fbarb&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

        filename = "test_WMSGetMap_KMDS_PointNetCDF_ffdd_windspeed_barb_barb.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_barb%2Fbarb&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

        # Test no outline
        filename = "test_WMSGetMap_KMDS_PointNetCDF_ffdd_windspeed_barb_barb_no_outline.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_barb_no_outline%2Fbarb&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

        filename = "test_WMSGetMap_KMDS_PointNetCDF_ta_volume.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature-volume&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

        filename = "test_WMSGetMap_KMDS_PointNetCDF_ta_disc.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature-disc&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMap_KMDS_With_Nan_PointNetCDF_pointstylepoint(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.testKMDS_With_Nan_PointNetCDF.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_pointstylepoint.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature&FORMAT=image/png&TRANSPARENT=TRUE",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_ffdd_windspeed_arrow_barb.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_arrow%2Fbarb&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_ffdd_windspeed_barb_barb.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_barb%2Fbarb&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

        # Test no outline
        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_ffdd_windspeed_barb_barb_no_outline.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ff_dd&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=windspeed_barb_no_outline%2Fbarb&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )

        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_ta_volume.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature-volume&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

        filename = "test_WMSGetMap_KMDS_With_Nan_PointNetCDF_ta_disc.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_With_Nan_PointNetCDF.xml&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=ta&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=temperature-disc&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetCapabilities_KMDS_PointNetCDF_dimension_filetimedate(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.testKMDS_PointNetCDF_filetimedate.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF_filetimedate.xml&SERVICE=WMS&request=getcapabilities",
            env=env,
        )
        obj1 = objectify.fromstring(re.sub(b' xmlns="[^"]+"', b"", data, count=1))
        foundTimeFromXML = obj1.findall("Capability/Layer/Layer/Dimension")[0]

        fileToCheck = f"{ADAGUC_PATH}/data/datasets/test/netcdfpointtimeseries/Actuele10mindataKNMIstations_20201220123000.nc"
        foundTimeFromFile = datetime.datetime.fromtimestamp(os.path.getmtime(fileToCheck), datetime.UTC).strftime("%Y-%m-%dT%H:%M:%SZ")

        self.assertEqual(foundTimeFromXML, foundTimeFromFile)

        filename = "test_WMSGetCapabilities_KMDS_PointNetCDF_dimension_filetimedate.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testKMDS_PointNetCDF_filetimedate&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=stationname&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=294179.7001580532,6411290.650918596,901204.9572071509,7199735.637765654&STYLES=&FORMAT=image/png32&TRANSPARENT=FALSE&BGCOLOR=0xFFFFA0",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="antialiasing")
        )

    def test_WMSGetMapQuantizeLow(self):
        AdagucTestTools().cleanTempDir()
        ADAGUC_PATH = os.environ["ADAGUC_PATH"]
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.tests.quantizelow.xml"
        env = {"ADAGUC_CONFIG": config}

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "testWMSGetCapabilities_quantizelow.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.quantizelow&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))
        self.assertEqual(status, 0)

    def test_WMSGetMapQuantizeHigh(self):
        AdagucTestTools().cleanTempDir()
        ADAGUC_PATH = os.environ["ADAGUC_PATH"]
        config = (
            ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.tests.quantizehigh.xml"
        )
        env = {"ADAGUC_CONFIG": config}

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "testWMSGetCapabilities_quantizehigh.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.quantizehigh&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))
        self.assertEqual(status, 0)

    def test_WMSGetMapQuantizeRound(self):
        AdagucTestTools().cleanTempDir()
        ADAGUC_PATH = os.environ["ADAGUC_PATH"]
        config = (
            ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.tests.quantizeround.xml"
        )
        env = {"ADAGUC_CONFIG": config}

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "testWMSGetCapabilities_quantizeround.xml"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.quantizelow&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))
        self.assertEqual(status, 0)

    def test_WMSGetMap_ODIMHDF5_RAD_CU21_PPZ_E05(self):
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.tests.ODIMHDF5.xml"
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_ODIMHDF5_RAD_CU21_PPZ_E05.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.ODIMHDF5&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=CAPPI&WIDTH=746&HEIGHT=927&CRS=EPSG%3A3857&BBOX=-8153802.59473168,773907.3916620318,-7198456.3109903205,1961046.808589968&STYLES=radar%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&&time=2022-08-30T22%3A35%3A00Z",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_DBScannerCleanFiles(self):
        """Testing cleanup system of filescanner using the retentionperiod function."""
        AdagucTestTools().cleanTempDir()
        ADAGUC_PATH = os.environ["ADAGUC_PATH"]
        ADAGUC_TMP = os.environ["ADAGUC_TMP"]

        config = ADAGUC_PATH + "/data/config/adaguc.tests.datasetsmall.xml"
        env = {"ADAGUC_CONFIG": config}

        # Setup directories
        AdagucTestTools().cleanTempDir()
        AdagucTestTools().mkdir_p(f"{ADAGUC_TMP}/cleandb")

        # Make a time recent to now (less then 7 days ago)
        def roundSeconds(dateTimeObject):
            newDateTime = dateTimeObject
            newDateTime = newDateTime.replace(second=0)
            return newDateTime.replace(microsecond=0)

        recenttimesteptowrite = roundSeconds(datetime.datetime.now(datetime.UTC)).isoformat()[0:19] + "Z"

        # Make the three filenames
        oldfile1 = f"{ADAGUC_TMP}/cleandb/csv-20200601T000000.csv"
        oldfile2 = f"{ADAGUC_TMP}/cleandb/csv-20200602T000000.csv"
        newfile1 = f"{ADAGUC_TMP}/cleandb/csv-{recenttimesteptowrite}.csv"

        # Make sure the files are not there.
        self.assertEqual(os.path.exists(oldfile1), False)
        self.assertEqual(os.path.exists(oldfile2), False)
        self.assertEqual(os.path.exists(newfile1), False)

        # print(f'Writing to {newfile1}')

        # Write files to disk ready to scan without cleanup
        with open(oldfile1, "w") as f:
            f.write('# time=2020-06-01T00:00:00Z\nlat,lon,Name,test\n48.1,0.25,"Station",60')
        with open(oldfile2, "w") as f:
            f.write('# time=2020-06-02T00:00:00Z\nlat,lon,Name,test\n48.1,0.25,"Station",60')
        with open(newfile1, "w") as f:
            f.write(f'# time={recenttimesteptowrite}\nlat,lon,Name,test\n48.1,0.25,"Station",60')

        ### Step 1 ###

        # Scan with adaguc.tests.cleandb-step1, cleanup DISABLED. All three timesteps should be found.
        DATASET = "adaguc.tests.cleandb-step1"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + f",{ADAGUC_PATH}/data/config/datasets/{DATASET}.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        # Make sure the files are still there.
        self.assertEqual(os.path.exists(oldfile1), True)
        self.assertEqual(os.path.exists(oldfile2), True)
        self.assertEqual(os.path.exists(newfile1), True)

        # Read getcapabilities and check the dimensions for the three expected values
        status, data, headers = AdagucTestTools().runADAGUCServer(
            f"DATASET={DATASET}&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=env,
        )
        xslt_root = etree.XML(re.sub(' xmlns="[^"]+"', "", data.decode("UTF-8"), count=1).encode("ascii"))
        dimvalues = xslt_root.findall("Capability/Layer/Layer/Dimension")[0].text
        expecteddimensionvalues = f"2020-06-01T00:00:00Z,2020-06-02T00:00:00Z,{recenttimesteptowrite}"
        self.assertEqual(expecteddimensionvalues, dimvalues)

        ### Step 2 ###

        # Scan with adaguc.tests.cleandb-step1, cleanup ENABLED, only the recent timestep should be left
        DATASET = "adaguc.tests.cleandb-step2"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + f",{ADAGUC_PATH}/data/config/datasets/{DATASET}.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        # Make sure the files are gone.
        self.assertEqual(os.path.exists(oldfile1), False)
        self.assertEqual(os.path.exists(oldfile2), False)
        self.assertEqual(os.path.exists(newfile1), True)

        # Read getcapabilities and check the dimensions
        status, data, headers = AdagucTestTools().runADAGUCServer(
            f"DATASET={DATASET}&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=env,
        )
        xslt_root = etree.XML(re.sub(' xmlns="[^"]+"', "", data.decode("UTF-8"), count=1).encode("ascii"))
        dimvalues = xslt_root.findall("Capability/Layer/Layer/Dimension")[0].text
        self.assertEqual(recenttimesteptowrite, dimvalues)

    def test_WMSGetMap_PNGFile_colortype2_bitdepth8(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -define png:color-type=2 -define png:bit-depth=8  png-100x100-ct2_bd8.png
        filename = "test_WMSGetMap_PNGFile_colortype2_bitdepth8.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct2_bd8.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortype2_bitdepth16(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -define png:color-type=2 -define png:bit-depth=16  png-100x100-ct2_bd16.png
        filename = "test_WMSGetMap_PNGFile_colortype2_bitdepth16.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct2_bd16.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortype3_bitdepth1(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100-boolean.png  -type palette  -colors 2  -define png:color-type=3 -define png:bit-depth=1 png-100x100-ct3_bd1.png
        filename = "test_WMSGetMap_PNGFile_colortype3_bitdepth1.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct3_bd1.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortype3_bitdepth4(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -type palette  -colors 16 -define png:color-type=3 -define png:bit-depth=4 png-100x100-ct3_bd4.png
        filename = "test_WMSGetMap_PNGFile_colortype3_bitdepth4.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct3_bd4.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortype3_bitdepth8(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -type palette -colors 256 -define png:color-type=3 -define png:bit-depth=8  png-100x100-ct3_bd8.png
        filename = "test_WMSGetMap_PNGFile_colortype3_bitdepth8.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct3_bd8.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortyp6_bitdepth8(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -define png:color-type=6 -define png:bit-depth=8  png-100x100-ct6_bd8.png
        filename = "test_WMSGetMap_PNGFile_colortype6_bitdepth8.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct6_bd8.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNGFile_colortyp6_bitdepth16(self):
        AdagucTestTools().cleanTempDir()
        # convert png-100x100.png  -define png:color-type=6 -define png:bit-depth=16  png-100x100-ct6_bd16.png
        filename = "test_WMSGetMap_PNGFile_colortype6_bitdepth16.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=png-100x100-ct6_bd16.png&&service=WMS&request=getmap&format=image/png32&layers=pngdata&width=100&height=100&CRS=EPSG:4326&STYLES=&EXCEPTIONS=INIMAGE&bbox=-90,-180,90,180",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_NearestRenderWithShadeIntervalFast(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.nearestshadeinterval.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_NearestRenderWithShadeIntervalFast.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=nearestshadeinterval&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=shadedstylefast%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_NearestRenderWithShadeIntervalPrecise(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.nearestshadeinterval.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetMap_NearestRenderWithShadeIntervalPrecise.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=nearestshadeinterval&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=shadedstyleprecise%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PNG_with_time(self):
        ### This tests a PNG file with a time dim set ###
        AdagucTestTools().cleanTempDir()

        # Read getcapabilities and check the dimensions
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            f"SOURCE=pngfile_with_time_dim.png&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=self.env,
        )
        xslt_root = etree.XML(re.sub(' xmlns="[^"]+"', "", data.decode("UTF-8"), count=1).encode("ascii"))
        dimvalues = xslt_root.findall("Capability/Layer/Layer/Dimension")[0].text
        self.assertEqual("2023-10-27T06:00:00Z", dimvalues)

    def test_WMSGetMap_PNG_with_time_and_reftime(self):
        ### This tests a PNG file with time and reference_time set ###
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_PNG_with_time_and_reftime.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            f"SOURCE=pngfile_with_time_and_reftime_dim.png&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities",
            env=self.env,
        )
        xslt_root = etree.XML(re.sub(' xmlns="[^"]+"', "", data.decode("UTF-8"), count=1).encode("ascii"))
        dimvalues = xslt_root.findall("Capability/Layer/Layer/Dimension")[0].text
        reftime_dimvalues = xslt_root.findall("Capability/Layer/Layer/Dimension")[1].text

        self.assertEqual("2023-10-28T00:00:00Z", dimvalues)
        self.assertEqual("2023-10-27T12:00:00Z", reftime_dimvalues)

    def test_WMSGetMap_GOES16_bes_geos_500m_airmass(self):
        ### This tests the geos projection ###
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_GOES16_bes_geos_500m_airmass.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=GOES16_bes-geos-500m_airmass_202305160100-100x100.png&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=pngdata&WIDTH=100&HEIGHT=100&CRS=EPSG%3A3857&BBOX=-8130499.94291223,258165.08437911526,-4701559.135087881,3327755.582274761&STYLES=auto%2Frgba&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)

        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_rotated_pole_RACMO(self):
        ### This tests the rotated_pole projection ###
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_rotated_pole_RACMO.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                ADAGUC_PATH + "/data/config/adaguc.autoresource.xml",
            ],
            isCGI=False,
            showLogOnError=False,
        )
        self.assertEqual(status, 0)

        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=test_rotated_pole_RACMO.nc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=pr_adjust,overlay&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=333149.64940493606,6414453.750108542,881082.573419756,7153112.588677192&STYLES=auto%2Frgba&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)

        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename, tolerance="geometry")
        )
        self.assertTrue(AdagucTestTools().compareFileSizes(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_dashed_contour_lines(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.dashedcontourlines.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)
        filename = "test_WMSGetMap_dashed_contour_lines.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.tests.dashedcontourlines&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=baselayer,dashed_contour_lines,overlay&WIDTH=773&HEIGHT=927&CRS=EPSG%3A3857&BBOX=-1572926.437674431,4261090.143221738,2101038.6845761645,8666996.570552012&STYLES=testdata_style_manycontours&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="antialiasing",
            )
        )  # Allowed pixel difference is huge, but only for very small number of pixels

    def test_WMSGetMap_dashed_contour_lines_arial(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.dashedcontourlines-arial.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)
        filename = "test_WMSGetMap_dashed_contour_lines_arial.png"
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.tests.dashedcontourlines&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=baselayer,dashed_contour_lines,overlay&WIDTH=773&HEIGHT=927&CRS=EPSG%3A3857&BBOX=-1572926.437674431,4261090.143221738,2101038.6845761645,8666996.570552012&STYLES=testdata_style_manycontours&FORMAT=image/png32&TRANSPARENT=TRUE&",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="antialiasing",
            )
        )

    def test_WMSGetMap_allow_encoded_proj4_params_attribute(self):
        ### This tests the rotated_pole projection ###
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMap_allow_encoded_proj4_params_attribute.png"

        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=issue-279/279-allow_encoded_proj4_params_attribute.nc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=prediction&WIDTH=150&HEIGHT=175&CRS=EPSG%3A3857&BBOX=333250.30526052,6493136.144375306,849393.56753148,7176591.901449695&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&&time=2023-08-18T08%3A00%3A00Z",
            env=self.env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)

        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSCMDUpdateDBPathFileInSubfolders(self):
        """
        This tests if the autofinddataset option correctly finds the file if it is in a subfolder
        """
        AdagucTestTools().cleanTempDir()
        # pylint: disable=unused-variable

        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml"
        args = [
            "--updatedb",
            "--autofinddataset",
            "--verboseoff",
            "--config",
            config,
            "--path",
            ADAGUC_PATH + "/data/datasets/test/RAD_NL25_PCP_CM_202106222000.h5",
        ]
        print(args)
        env = {"ADAGUC_CONFIG": config}
        status, data, headers = AdagucTestTools().runADAGUCServer(args=args, env=env, isCGI=False, showLogOnError=True, showLog=True)
        self.assertEqual(status, 0)

        # filename = "test_WMSCMDUpdateDBPathFileInSubfoldersGetCapabilities.xml"
        # env = {"ADAGUC_CONFIG": config}
        # status, data, headers = AdagucTestTools().runADAGUCServer(
        #     "dataset=adaguc.testScanPathSubfolder&SERVICE=WMS&request=getcapabilities",
        #     env=env,
        # )
        # AdagucTestTools().writetofile(self.testresultspath + filename, data)
        # self.assertEqual(status, 0)
        # self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSCMDUpdateDBPathFileWithNonMatchingPath(self):
        """
        This tests if the autofinddataset option correctly finds the file if it is in a subfolder
        """
        AdagucTestTools().cleanTempDir()
        clean_postgres()
        # pylint: disable=unused-variable

        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        args = [
            "--updatedb",
            "--autofinddataset",
            "--verboseoff",
            "--config",
            config,
            "--path",
            ADAGUC_PATH + "data/datasets/test_suffix/RAD_NL25_PCP_CM_202106222000_suffix.h5",
        ]
        print(args)
        env = {"ADAGUC_CONFIG": config}
        status, data, headers = AdagucTestTools().runADAGUCServer(args=args, env=env, isCGI=False, showLogOnError=True, showLog=False)
        self.assertEqual(status, 0)

        filename = "test_WMSCMDUpdateDBPathFileWithNonMatchingPathGetCapabilities.xml"
        env = {"ADAGUC_CONFIG": config}
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.testScanPathSubfolderSuffix&SERVICE=WMS&request=getcapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetMapWithHarmWindBarbs(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithHarmWindBarbs_without_outline.png"
        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + ",adaguc.tests.harm_windbarbs.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.harm_windbarbs&SERVICE=WMS&SERVICE=WMS&=&=&VERSION=1.3.0&REQUEST=GetMap&LAYERS=wind__at_10m&WIDTH=914&HEIGHT=966&CRS=EPSG:3857&BBOX=10144.960912989336,6256275.017522922,1229386.3384520854,7544882.425294002&STYLES=Windbarbs&FORMAT=image/png&TRANSPARENT=FALSE&time=2023-09-30T06:00:00Z&DIM_reference_time=2023-09-28T06:00:00Z&BGCOLOR=0x000000&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="geometry",
            )
        )

    def test_WMSGetMapWithHarmWindBarbsWithText(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithHarmWindBarbs_without_outline_with_text.png"
        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + ",adaguc.tests.harm_windbarbs.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.harm_windbarbs&SERVICE=WMS&SERVICE=WMS&=&=&VERSION=1.3.0&REQUEST=GetMap&LAYERS=wind__at_10m&WIDTH=914&HEIGHT=966&CRS=EPSG:3857&BBOX=10144.960912989336,6256275.017522922,1229386.3384520854,7544882.425294002&STYLES=Windbarbwithnumbers&FORMAT=image/png&TRANSPARENT=FALSE&time=2023-09-30T06:00:00Z&DIM_reference_time=2023-09-28T06:00:00Z&BGCOLOR=0x000000&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="antialiasing",
            )
        )

    def test_WMSGetMapWithHarmShadedWindSpeed(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWithHarmShadedWindSpeed.png"
        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        status, data, _ = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + ",adaguc.tests.harm_windbarbs.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, _ = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.harm_windbarbs&SERVICE=WMS&SERVICE=WMS&=&=&VERSION=1.3.0&REQUEST=GetMap&LAYERS=wind__at_10m&WIDTH=914&HEIGHT=966&CRS=EPSG:3857&BBOX=10144.960912989336,6256275.017522922,1229386.3384520854,7544882.425294002&STYLES=windbarbs_kts&FORMAT=image/png&TRANSPARENT=FALSE&time=2023-09-30T06:00:00Z&DIM_reference_time=2023-09-28T06:00:00Z&BGCOLOR=0x000000&",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="geometry",
            )
        )

    def test_WMSGetMapWindComponentsAllNorthEuropeStereoGraphic(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWindComponentsAllNorth.png"
        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + ",adaguc_tests_xycomponents_all_north.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc_tests_xycomponents_all_north&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=wind-hagl&WIDTH=512&HEIGHT=512&CRS=EPSG%3A3575&BBOX=-4094182.3312461236,-6387609.657566892,3335917.464195122,23694.56643311167&STYLES=windbarbs_kts&FORMAT=image/png&TRANSPARENT=TRUE&&time=2017-10-15T07%3A31%3A52Z",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="geometry",
            )
        )

    def test_WMSGetMapWindComponentsAllNorthMercator(self):
        AdagucTestTools().cleanTempDir()
        filename = "test_WMSGetMapWindComponentsAllNorthMercator.png"
        config = ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            args=[
                "--updatedb",
                "--config",
                config + ",adaguc_tests_xycomponents_all_north.xml",
            ],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc_tests_xycomponents_all_north&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=wind-hagl&WIDTH=512&HEIGHT=512&CRS=EPSG%3A3857&BBOX=-9704794.415410386,1643015.5210643038,11614624.422801377,20039172.20990392&STYLES=windbarbs_kts&FORMAT=image/png&TRANSPARENT=TRUE&&time=2017-10-15T07%3A31%3A52Z",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareImage(
                self.expectedoutputsspath + filename,
                self.testresultspath + filename,
                tolerance="geometry",
            )
        )

    def test_WMSGetMap_EPSG3067(self):
        AdagucTestTools().cleanTempDir()

        filename = "test_WMSGetMap_EPSG3067.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=testdata.nc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=910&HEIGHT=616&CRS=EPSG%3A3067&BBOX=-2516792.8416,5070666.2762,1222957.3650,8248146.2901&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_Issue311_WMSGetCapabilities_DimensionUnits(self):
        """
        Tests if the right units are propagated from the layer configuration to the GetCapabilities file
        See https://github.com/KNMI/adaguc-server/issues/311
        """
        AdagucTestTools().cleanTempDir()

        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.311-getcapabilities-dimension-units.xml"
        )
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_DimensionUnits.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.tests.311-getcapabilities-dimension-units&service=WMS&request=GetCapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetMap_WithCaching(self):
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/adaguc.tests.cacheheader.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer("SERVICE=WMS&request=getcapabilities", {"ADAGUC_CONFIG": config})
        self.assertEqual(headers, ["Content-Type:text/xml", "Cache-Control:max-age=60"])

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00&DIM_member=member3",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If some dims are specfied with current, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=current&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If some dims are specfied incorrectly, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00.000Z&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied, we expect a longer caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=7200"])

        # If all dims are specfied, but time is without zulue, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied, but time contains millieseconds, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00.000Z&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied, but time is current, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=current&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied except time, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&DIM_member=member3&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied except member, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        # If all dims are specfied except height, we expect a shorter caching interval.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&DIM_member=member3&",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        #### From here, dimension 'member' is fixed to 'member4'
        # If we query member with same value as what it is fixed to, we get long cache
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_fixed&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&DIM_member=member4&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=7200"])

        # If we query member with different value as what it is fixed to, we get long cache. Fixed values wins from queried value.
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_fixed&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&DIM_member=member2&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=7200"])

        # If we don't provide query at all for member, we should get long cache
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_fixed&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=7200"])

        # Unfixed, unprovided dimension should still result in short cache
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_fixed&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

        #### From here, dimension 'member' is hidden, its value comes from the layer and cannot be requested
        # If all other dims are specified, we get long cache
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_hidden&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z&elevation=5000",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=7200"])

        # A visible dimension that is not provided still results in short cache
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_with_hidden&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&COLORSCALERANGE=0,1&time=2017-01-01T00:05:00Z",
            {"ADAGUC_CONFIG": config},
        )
        self.assertEqual(headers, ["Content-Type:image/png", "Cache-Control:max-age=60"])

    def test_WMSGetMap_IrregularGrid_1Dimensional_latlon(self):
        """
        This will test  a file where lon and lat variables have irregular spacing. These variables are still 1 dimensional.
        """
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"

        filename = "test_WMSGetMap_IrregularGrid_1Dimensional_latlon.png"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_1Dlat1Dlon_grid.nc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_var_1&WIDTH=512&HEIGHT=320&CRS=EPSG:3857&BBOX=-1612507.3080954754,5830283.642777597,1616299.7724732205,7796173.721992844&STYLES=auto/nearest&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0x0000FF&DIM_extra=0&time=2017-01-01T00:10:00Z&colorscalerange=0,2&",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_IrregularGrid_1Dimensional_latlon_nextdimensionstep(self):
        """
        This will test  a file where lon and lat variables have irregular spacing. These variables are still 1 dimensional. Dimensions have been changed to allow for generating another new image.
        """
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"

        filename_getcapabilities = "test_WMSGetMap_IrregularGrid_1Dimensional_latlon_nextdimensionstep_getcapabilities.xml"

        filename = "test_WMSGetMap_IrregularGrid_1Dimensional_latlon_nextdimensionstep.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_1Dlat1Dlon_grid.nc&SERVICE=WMS&request=GetCapabilities",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename_getcapabilities, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareGetCapabilitiesXML(
                self.testresultspath + filename_getcapabilities,
                self.expectedoutputsspath + filename_getcapabilities,
            )
        )

        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_1Dlat1Dlon_grid.nc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_var_1&WIDTH=512&HEIGHT=320&CRS=EPSG%3A3857&BBOX=-1612507.3080954754,5830283.642777597,1616299.7724732205,7796173.721992844&STYLES=auto/nearest&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFF0000&DIM_extra=0.8&time=2017-01-01T00:11:00Z&colorscalerange=0,2&",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_IrregularGrid_2Dimensional_latlon_nextdimensionstep(self):
        """
        This will test  a file where lon and lat variables have irregular spacing. These lat/lon variables are 2D. Dimensions have been changed to allow for generating another new image.
        """
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"

        filename_getcapabilities = "test_WMSGetMap_IrregularGrid_2Dimensional_latlon_nextdimensionstep_getcapabilities.xml"

        filename = "test_WMSGetMap_IrregularGrid_2Dimensional_latlon_nextdimensionstep.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_2Dlat2Dlon_grid.nc&SERVICE=WMS&request=GetCapabilities",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename_getcapabilities, data)
        self.assertEqual(status, 0)
        self.assertTrue(
            AdagucTestTools().compareGetCapabilitiesXML(
                self.testresultspath + filename_getcapabilities,
                self.expectedoutputsspath + filename_getcapabilities,
            )
        )

        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_2Dlat2Dlon_grid.nc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_var_1&WIDTH=512&HEIGHT=320&CRS=EPSG%3A3857&BBOX=-162669.9922884648,6411680.00083944,1827705.159150465,10780913.16460056&STYLES=auto/nearest&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFF0000&DIM_extra=0.8&time=2017-01-01T00:11:00Z&colorscalerange=0,2&",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_IrregularGrid_issue_316_double_precision_type(self):
        """
        This will test  a file where lon and lat variables have irregular spacing. These lat/lon variables are 2D. Dimensions have been changed to allow for generating another new image.
        """
        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"

        filename = "test_WMSGetMap_IrregularGrid_issue_316_double_precision_type.png"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_2Dlat2Dlon_grid_doubleprecision.nc&SERVICE=WMS&request=GetCapabilities",
            {"ADAGUC_CONFIG": config},
        )

        self.assertEqual(status, 0)
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "source=example_file_irregular_2Dlat2Dlon_grid_doubleprecision.nc&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data_var_1&WIDTH=512&HEIGHT=320&CRS=EPSG%3A3857&BBOX=-162669.9922884648,6411680.00083944,1827705.159150465,10780913.16460056&STYLES=auto/nearest&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFF0000&DIM_extra=0.8&time=2017-01-01T00:11:00Z&colorscalerange=0,2&",
            {"ADAGUC_CONFIG": config},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_error_on_wrong_dataset(self):
        AdagucTestTools().cleanTempDir()
        status, data, headers = AdagucTestTools().runADAGUCServer(
            url="DATASET=nonexisting&&SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=countryborders&WIDTH=910&HEIGHT=562&SRS=EPSG%3A3857&BBOX=-30765124.555160142,-19000000,30765124.555160142,19000000&STYLES=&FORMAT=image/png&TRANSPARENT=TRUE&",
            showLogOnError=False,
            env={"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.dataset.xml"},
        )
        # Should return 404 Not Found
        self.assertEqual(status, 404)

    def test_WMSGetMap_error_on_existing_dataset_wrong_layer(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.nearestshadeinterval.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.nearestshadeinterval&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=shadedstylefast%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            env=env,
        )
        # Layer exists, should return 0
        self.assertEqual(status, 0)

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.nearestshadeinterval&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdatanonexisting&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=shadedstylefast%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&",
            showLogOnError=False,
            env=env,
        )
        # Layer does not exist, should return 404
        self.assertEqual(status, 404)

    def test_WMSGetCapabilities_no_error_on_existing_dataset_misconfigured_layer(self):
        AdagucTestTools().cleanTempDir()
        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.datasetwithmisconfiguredlayer.xml"
        )
        env = {"ADAGUC_CONFIG": config}
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            showLogOnError=False,
            args=["--updatedb", "--config", config],
            env=self.env,
            isCGI=False,
        )
        self.assertEqual(status, 66)

        filename = "test_WMSGetCapabilities_no_error_on_existing_dataset_misconfigured_layer.xml"

        status, data, headers = AdagucTestTools().runADAGUCServer(
            "DATASET=adaguc.tests.datasetwithmisconfiguredlayer&SERVICE=WMS&request=GetCapabilities",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        # should return 0
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMSGetCapabilities_403_default_time_referenced_to_forecast_time(self):
        """
        See https://github.com/KNMI/adaguc-server/issues/403
        """
        AdagucTestTools().cleanTempDir()

        config = (
            ADAGUC_PATH
            + "/data/config/adaguc.tests.dataset.xml,"
            + ADAGUC_PATH
            + "/data/config/datasets/adaguc.tests.403_default_time_referenced_to_forecast_time.xml"
        )
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMSGetCapabilities_403_default_time_referenced_to_forecast_time.xml"
        # pylint: disable=unused-variable
        status, data, headers = AdagucTestTools().runADAGUCServer(
            "dataset=adaguc.tests.403_default_time_referenced_to_forecast_time&service=WMS&request=GetCapabilities",
            {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml"},
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareGetCapabilitiesXML(self.testresultspath + filename, self.expectedoutputsspath + filename))

    def test_WMS_MultiDim_PreconfiguredDataBaseTable(self):
        """A dataset configuration with multiple dimensions and a DataBaseTable should work"""

        AdagucTestTools().cleanTempDir()
        config = ADAGUC_PATH + "/data/config/adaguc.tests.dataset.xml," + ADAGUC_PATH + "/data/config/datasets/multi_dim.xml"
        env = {"ADAGUC_CONFIG": config}
        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", config], env=self.env, isCGI=False)
        self.assertEqual(status, 0)

        filename = "test_WMS_MultiDim_PreconfiguredDataBaseTable.png"
        status, data, _ = AdagucTestTools().runADAGUCServer(
            "DATASET=multi_dim&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=my_testdata&WIDTH=193&HEIGHT=333&CRS=EPSG%3A3857&BBOX=521390.29046548845,6703587.877386019,789268.3657551267,7165781.654958297&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&&time=2024-06-01T02%3A00%3A00Z&DIM_reference_time=2024-06-01T00%3A00%3A00Z&DIM_height=40",
            env=env,
        )
        AdagucTestTools().writetofile(self.testresultspath + filename, data)
        self.assertEqual(status, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename, self.testresultspath + filename))

    def test_WMSGetMap_PASCAL_probabilities_manydims_timewindow(self):
        AdagucTestTools().cleanTempDir()
        filename_getcapabilities = "test_WMSGetCapabilities_PASCAL_probabilities_manydims_timewindow.xml"
        filename_getmap = "test_WMSGetMap_PASCAL_probabilities_manydims_timewindow.png"

        (
            status_getcapabilities,
            data_getcapabilities,
            _,
        ) = AdagucTestTools().runADAGUCServer(
            "source=pascal/NetCDF4_probabilities_greater_than_or_equal_to_36_1_0_12_2025-07-02T10_00_00Z_2025-07-02T00_00_00Z%2Enc&SERVICE=WMS&&REQUEST=GetCapabilities&version=1.3.0",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(
            self.testresultspath + filename_getcapabilities,
            data_getcapabilities,
        )

        status_getmap, data_getmap, _ = AdagucTestTools().runADAGUCServer(
            "source=pascal/NetCDF4_probabilities_greater_than_or_equal_to_36_1_0_12_2025-07-02T10_00_00Z_2025-07-02T00_00_00Z%2Enc&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=probabilities&WIDTH=256&HEIGHT=256&CRS=EPSG%3A3857&BBOX=-185283.26353977562,6054605.908001992,1548392.0145409694,7814973.6460993765&STYLES=auto%2Fnearest&FORMAT=image/png&TRANSPARENT=TRUE&&DIM_time_window=1&time=2025-07-02T10%3A00%3A00Z&DIM_reference_time=2025-07-02T00%3A00%3A00Z&DIM_radius=0.12&DIM_condition=greater_than_or_equal_to_36&0.5572985210530884",
            env=self.env,
            args=["--report"],
        )
        AdagucTestTools().writetofile(self.testresultspath + filename_getmap, data_getmap)

        self.assertEqual(status_getcapabilities, 0)
        self.assertTrue(
            AdagucTestTools().compareGetCapabilitiesXML(
                self.testresultspath + filename_getcapabilities,
                self.expectedoutputsspath + filename_getcapabilities,
            )
        )

        self.assertEqual(status_getmap, 0)
        self.assertTrue(AdagucTestTools().compareImage(self.expectedoutputsspath + filename_getmap, self.testresultspath + filename_getmap))

    def test_wms_getmap_symbolinterval_northseastations(self):
        """
        Test for symbolinterval rendering
        """
        env = make_adaguc_env("adaguc.tests.symbolinterval", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        run_adaguc_and_compare_image(
            env,
            "test_wms_getmap_symbolinterval_northseastations.png",
            "DATASET=adaguc.tests.symbolinterval&SERVICE=WMS&&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=helicopter&WIDTH=300&HEIGHT=400&CRS=EPSG%3A3857&BBOX=119648.22240617475,6471500.3895983845,902354.9593630233,7715343.987244269&STYLES=helicopter%2Fpoint&FORMAT=image/png&TRANSPARENT=FALSE",
            tolerance="antialiasing",
        )

    def test_wms_getmap_palette_overwrite_erases_background(self):
        """
        A <palette alpha="-1"> entry must unconditionally overwrite the destination pixel (even to
        fully transparent) instead of being skipped like an ordinary alpha=0 blend would be. With
        TRANSPARENT=FALSE the canvas starts filled with the opaque BGCOLOR; every in-range testdata
        pixel must come out black (the 24bpp writer's encoding for alpha=0 - see write_png.cpp),
        not left as the red background. Regression test for the "overwrite" convention documented
        on CStyleConfiguration::drawPixelFromPaletteIndex.
        """
        env = make_adaguc_env("adaguc.tests.palette_overwrite", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        run_adaguc_and_compare_image(
            env,
            "test_wms_getmap_palette_overwrite_erases_background.png",
            "DATASET=adaguc.tests.palette_overwrite&SERVICE=WMS&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=testdata&WIDTH=256&HEIGHT=256&CRS=EPSG%3A4326&BBOX=30,-30,75,30&STYLES=overwrite_erase%2Fnearest&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFF0000",
        )

    # Issue #878: xarray writes a str coordinate as a fixed-length char array, char risk_profile(risk_profile, string16)
    # with _Encoding = "utf-8". Each row is one string value of the risk_profile dimension.
    FIXED_LENGTH_STRING_DIMENSION_VALUES = [
        "gust gte 60 kph",
        "gust gte 75 kph",
        "gust gte 90 kph",
        "gust gte 100 kph",
        "gust gte 115 kph",
        "gust gte 120 kph",
        "gust gte 130 kph",
    ]

    def test_WMSGetCapabilities_fixed_length_string_dimension(self):
        AdagucTestTools().cleanTempDir()
        status, data, _ = AdagucTestTools().runADAGUCServer(
            "source=test_fixed_length_string_dimension.nc&SERVICE=WMS&request=getcapabilities", env=self.env
        )
        self.assertEqual(status, 0)
        # The char coordinate variable risk_profile(risk_profile, string16) is a dimension, not a layer
        self.assertNotIn(b"misconfigured", data)
        root = etree.fromstring(data)
        namespaces = {"wms": "http://www.opengis.net/wms"}
        layer_names = root.xpath("//wms:Layer[wms:Name]/wms:Name/text()", namespaces=namespaces)
        self.assertEqual(layer_names, ["probability"])
        layer = root.xpath("//wms:Layer[wms:Name='probability']", namespaces=namespaces)[0]
        dimension = layer.xpath("wms:Dimension[@name='risk_profile']", namespaces=namespaces)[0]
        self.assertEqual(dimension.text.split(","), self.FIXED_LENGTH_STRING_DIMENSION_VALUES)
        self.assertIn(dimension.get("default"), self.FIXED_LENGTH_STRING_DIMENSION_VALUES)

    def test_WMSGetFeatureInfo_fixed_length_string_dimension(self):
        AdagucTestTools().cleanTempDir()
        # The probability field is 10 * the index of the risk profile
        for index, risk_profile in enumerate(self.FIXED_LENGTH_STRING_DIMENSION_VALUES):
            with self.subTest(risk_profile=risk_profile):
                status, data, _ = AdagucTestTools().runADAGUCServer(
                    "source=test_fixed_length_string_dimension.nc&SERVICE=WMS&REQUEST=GetFeatureInfo&VERSION=1.3.0"
                    "&LAYERS=probability&QUERY_LAYERS=probability&CRS=EPSG%3A4326&BBOX=50.5,3.5,53.5,6.5&WIDTH=3&HEIGHT=3&I=1&J=1"
                    f"&STYLES=&INFO_FORMAT=application/json&DIM_risk_profile={urllib.parse.quote(risk_profile)}",
                    env=self.env,
                )
                self.assertEqual(status, 0)
                self.assertEqual(float(json.loads(data)[0]["data"][risk_profile]), index * 10)
