"""
Tests KNMI HDF5 lightning (LGT) files, data/datasets/lgt/LGT_NL25_LAM_05M_202605030400.h5 (37 discharges):

- The discharges are grouped into lightning flashes (point data): a discharge at most 1 second and 10 km from a discharge
  of a flash belongs to that flash. A flash is placed at the middle of its first and last discharge, its event_type is 4
  (ground flash) when it has a ground stroke (4) or return stroke (5), otherwise 0 (cloud flash).
- The image grids (discharges per km2) are read by layers with <DataReader mode="grid">HDF5</DataReader>.

See data/config/datasets/LGT_NL25_LAM_05M.xml.
"""

import json
import xml.etree.ElementTree as ET

import pytest
from adaguc.AdagucTestTools import AdagucTestTools

from conftest import make_adaguc_autoresource_env, make_adaguc_env, run_adaguc_and_compare_image, update_db

TIME = "2026-05-03T04:00:00Z"
SOURCE = "lgt/LGT_NL25_LAM_05M_202605030400.h5"
WMS_NS = {"wms": "http://www.opengis.net/wms"}

# The 11 flashes of the 37 discharges: (latitude, longitude, event_type, number_of_discharges, time_offset of the first discharge)
FLASHES = [
    (52.59795, 7.32780, 4, 6, 18.162142),
    (52.50965, 7.27990, 0, 2, 18.486356),
    (52.55130, 7.05020, 0, 1, 18.438604),
    (52.55780, 7.01980, 0, 1, 36.607986),
    (52.34250, 6.93360, 0, 1, 68.196176),
    (52.54320, 7.30215, 4, 4, 113.030773),
    (52.51590, 7.26580, 4, 10, 185.894976),
    (52.61670, 7.35770, 0, 1, 186.335653),
    (53.83290, 7.20845, 4, 3, 230.672734),
    (52.55035, 7.30880, 0, 2, 239.453873),
    (52.58385, 7.33985, 0, 6, 295.047020),
]


def get_feature_info(env, layers, lat, lon, source=None):
    """GetFeatureInfo at lat/lon, returns {layername: value}"""
    d = 0.0005
    query = (
        f"SERVICE=WMS&VERSION=1.1.1&REQUEST=GetFeatureInfo&LAYERS={layers}&QUERY_LAYERS={layers}&SRS=EPSG:4326"
        f"&BBOX={lon - d},{lat - d},{lon + d},{lat + d}&WIDTH=100&HEIGHT=100&X=50&Y=50&INFO_FORMAT=application/json&time={TIME}"
    )
    query = f"source={source}&{query}" if source else f"dataset=LGT_NL25_LAM_05M&{query}"
    status, data, _ = AdagucTestTools().runADAGUCServer(query, env=env)
    assert status == 0
    return {result["layername"]: result["data"][TIME] for result in json.loads(data)}


def get_layer_names(env, query):
    status, data, _ = AdagucTestTools().runADAGUCServer(query, env=env)
    assert status == 0
    root = ET.fromstring(data.decode())
    return {name.text for name in root.findall(".//wms:Layer/wms:Name", WMS_NS)}, root


class TestLightning:
    testresultspath = "testresults/TestLightning/"
    expectedoutputsspath = "expectedoutputs/TestLightning/"
    AdagucTestTools().mkdir_p(testresultspath)

    def dataset_env(self):
        env = make_adaguc_env("LGT_NL25_LAM_05M.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        return env

    def test_lightning_dataset_getcapabilities(self):
        layer_names, root = get_layer_names(self.dataset_env(), "dataset=LGT_NL25_LAM_05M&SERVICE=WMS&REQUEST=GetCapabilities")
        assert {"lightning", "lightning_count_all", "lightning_count_cg"} <= layer_names
        for layer in root.findall(".//wms:Layer", WMS_NS):
            if layer.findtext("wms:Name", namespaces=WMS_NS) in ("lightning", "lightning_count_all", "lightning_count_cg"):
                assert layer.find("wms:Dimension[@name='time']", WMS_NS).text == TIME

    def test_lightning_dataset_getmap_flashes(self):
        run_adaguc_and_compare_image(
            self.dataset_env(),
            "test_lightning_dataset_getmap_flashes.png",
            "dataset=LGT_NL25_LAM_05M&SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=lightning&STYLES="
            f"&SRS=EPSG:4326&BBOX=6.85,52.3,7.45,53.9&WIDTH=300&HEIGHT=800&FORMAT=image/png&TRANSPARENT=FALSE&time={TIME}",
            tolerance="antialiasing",
        )

    def test_lightning_dataset_getmap_grid_and_flashes(self):
        """The grid and the flashes of the same file in one request"""
        run_adaguc_and_compare_image(
            self.dataset_env(),
            "test_lightning_dataset_getmap_grid_and_flashes.png",
            "dataset=LGT_NL25_LAM_05M&SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=lightning_count_all,lightning&STYLES="
            f"&SRS=EPSG:4326&BBOX=6.9,52.3,7.6,52.75&WIDTH=700&HEIGHT=450&FORMAT=image/png&TRANSPARENT=FALSE&time={TIME}",
            tolerance="antialiasing",
        )

    @pytest.mark.parametrize(
        ("lat", "lon", "expected_all", "expected_cg"),
        [
            (52.5882, 7.3273, "2.000000", "2.000000"),  # Two ground strokes in this pixel
            (53.8356, 7.2091, "2.000000", "1.000000"),  # A ground stroke and a cloud discharge
            (52.0000, 5.0000, "0.000000", "0.000000"),  # No lightning
        ],
    )
    def test_lightning_dataset_getfeatureinfo_grid(self, lat, lon, expected_all, expected_cg):
        values = get_feature_info(self.dataset_env(), "lightning_count_all,lightning_count_cg", lat, lon)
        assert values == {"lightning_count_all": expected_all, "lightning_count_cg": expected_cg}

    def test_lightning_autowms_getcapabilities(self):
        """Autowms lists the flash variables and the image grids"""
        env = make_adaguc_autoresource_env()
        layer_names, _ = get_layer_names(env, f"source={SOURCE}&SERVICE=WMS&REQUEST=GetCapabilities")
        assert {"discharge1.event_type", "discharge1.number_of_discharges", "discharge1.current", "image1.image_data", "image2.image_data"} <= layer_names

    @pytest.mark.parametrize(("lat", "lon", "event_type", "number_of_discharges", "time_offset"), FLASHES)
    def test_lightning_autowms_getfeatureinfo_flashes(self, lat, lon, event_type, number_of_discharges, time_offset):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "discharge1.event_type,discharge1.number_of_discharges,discharge1.time_offset", lat, lon, source=SOURCE)
        assert float(values["discharge1.event_type"]) == event_type
        assert float(values["discharge1.number_of_discharges"]) == number_of_discharges
        assert float(values["discharge1.time_offset"]) == pytest.approx(time_offset, abs=1e-4)

    def test_lightning_autowms_getfeatureinfo_grid(self):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "image1.image_data,image2.image_data", 52.5882, 7.3273, source=SOURCE)
        assert values == {"image1.image_data": "2.000000", "image2.image_data": "2.000000"}
