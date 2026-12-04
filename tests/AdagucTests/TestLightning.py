"""
Tests KNMI HDF5 lightning (LGT) files, data/datasets/lgt/LGT_NL25_LAM_05M_202605030400.h5 (37 discharges):

- The discharges are converted to lightning events (point data) like KNMI's sesarpcp_lgt.py: a ground stroke (4) or return
  stroke (5) is a cloud to ground event (event_type 2), a cloud to cloud discharge (13) a cloud to cloud event (event_type 1).
  An old format cloud to cloud discharge, a start (1), continuations (2) and an end (3), is one cloud to cloud event at the
  middle of its start and end, an end without a start a cloud to cloud event at that discharge. Isolated events (0) and
  unknown event types are skipped.
- The image grids (discharges per km2) are read by layers with <DataReader mode="grid">HDF5</DataReader>.

See data/config/datasets/LGT_NL25_LAM_05M.xml.
"""

import io
import json
import xml.etree.ElementTree as ET

import pytest
from PIL import Image
from adaguc.AdagucTestTools import AdagucTestTools

from conftest import make_adaguc_autoresource_env, make_adaguc_env, run_adaguc_and_compare_image, update_db

TIME = "2026-05-03T04:00:00Z"
SOURCE = "lgt/LGT_NL25_LAM_05M_202605030400.h5"
WMS_NS = {"wms": "http://www.opengis.net/wms"}

# The 37 lightning events of the 37 discharges, as sesarpcp_lgt.py computes them (1 cloud to cloud, 2 cloud to ground):
# (latitude, longitude, event_type, time_offset). Every discharge is one event, so number_of_discharges is 1.
EVENTS = [
    (52.58820, 7.32730, 2, 18.162142),
    (52.57400, 7.41790, 1, 18.201346),
    (52.53480, 7.29050, 1, 18.439271),
    (52.52050, 7.32770, 1, 18.439984),
    (52.58320, 7.34080, 2, 18.485778),
    (52.49570, 7.29600, 1, 18.486356),
    (52.60770, 7.32830, 1, 18.532010),
    (52.52360, 7.26380, 1, 18.641661),
    (52.55130, 7.05020, 1, 18.438604),
    (52.55780, 7.01980, 1, 36.607986),
    (52.34250, 6.93360, 1, 68.196176),
    (52.50520, 7.31190, 1, 113.030773),
    (52.53100, 7.30870, 1, 113.031222),
    (52.54770, 7.28260, 2, 113.031753),
    (52.58120, 7.29240, 1, 113.377786),
    (52.54110, 7.34140, 1, 185.894976),
    (52.53780, 7.34570, 1, 185.901591),
    (52.54400, 7.35350, 1, 186.058175),
    (52.58850, 7.34330, 1, 186.082479),
    (52.53670, 7.26540, 1, 186.136546),
    (52.52510, 7.38160, 1, 186.165595),
    (52.60140, 7.32710, 1, 186.167703),
    (52.58650, 7.32880, 2, 186.180299),
    (52.53550, 7.21720, 1, 186.232163),
    (52.49070, 7.19020, 1, 186.237693),
    (52.61670, 7.35770, 1, 186.335653),
    (53.83560, 7.20910, 2, 230.672734),
    (53.83250, 7.20180, 1, 230.698157),
    (53.83020, 7.20780, 1, 230.699693),
    (52.54730, 7.32740, 1, 239.453873),
    (52.55340, 7.29020, 1, 239.609296),
    (52.55510, 7.33530, 1, 295.047020),
    (52.55120, 7.35110, 1, 295.047728),
    (52.57710, 7.31770, 1, 295.263017),
    (52.59620, 7.29730, 1, 295.330291),
    (52.56370, 7.37510, 1, 295.339638),
    (52.61260, 7.34440, 1, 295.340174),
]

# Old format cloud to cloud discharges, in lgt_oldformat/: discharges 15 to 21 of the file above are changed to a start (1),
# two continuations (2), an end (3), an isolated event (0), an unknown event type (99) and a second end (3) without a new
# start. Unlike sesarpcp_lgt.py, which pairs that end with the same start again, it is a cloud to cloud event of only that
# discharge. (latitude, longitude, event_type, number_of_discharges, time_offset)
OLD_FORMAT_SOURCE = "lgt_oldformat/LGT_NL25_LAM_05M_202605030400.h5"
OLD_FORMAT_EVENTS = [
    (52.56480, 7.34235, 1, 4, 185.988728),  # Middle of start 15 and end 18
    (52.60140, 7.32710, 1, 1, 186.167703),  # Discharge 21, the second end, without a start
    (52.58650, 7.32880, 2, 1, 186.180299),  # Discharge 22, a ground stroke
]
OLD_FORMAT_SKIPPED = [
    (52.53670, 7.26540),  # Discharge 19, isolated event
    (52.52510, 7.38160),  # Discharge 20, unknown event type
]

# A file without discharges, in lgt_empty/: discharge1 has number_discharges 0 and one all zero placeholder entry, at 0N 0E,
# which is not a discharge. The grids are all zero.
EMPTY_SOURCE = "lgt_empty/LGT_NL25_LAM_05M_202605030400.h5"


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

    @pytest.mark.parametrize(("lat", "lon", "event_type", "time_offset"), EVENTS)
    def test_lightning_autowms_getfeatureinfo_events(self, lat, lon, event_type, time_offset):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "discharge1.event_type,discharge1.number_of_discharges,discharge1.time_offset", lat, lon, source=SOURCE)
        assert float(values["discharge1.event_type"]) == event_type
        assert float(values["discharge1.number_of_discharges"]) == 1
        assert float(values["discharge1.time_offset"]) == pytest.approx(time_offset, abs=1e-4)

    @pytest.mark.parametrize(("lat", "lon", "event_type", "number_of_discharges", "time_offset"), OLD_FORMAT_EVENTS)
    def test_lightning_autowms_getfeatureinfo_old_format_events(self, lat, lon, event_type, number_of_discharges, time_offset):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "discharge1.event_type,discharge1.number_of_discharges,discharge1.time_offset", lat, lon, source=OLD_FORMAT_SOURCE)
        assert float(values["discharge1.event_type"]) == event_type
        assert float(values["discharge1.number_of_discharges"]) == number_of_discharges
        assert float(values["discharge1.time_offset"]) == pytest.approx(time_offset, abs=1e-4)

    @pytest.mark.parametrize(("lat", "lon"), OLD_FORMAT_SKIPPED)
    def test_lightning_autowms_getfeatureinfo_old_format_skipped(self, lat, lon):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "discharge1.event_type", lat, lon, source=OLD_FORMAT_SOURCE)
        assert values["discharge1.event_type"] == "nodata"

    def test_lightning_autowms_getfeatureinfo_grid(self):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "image1.image_data,image2.image_data", 52.5882, 7.3273, source=SOURCE)
        assert values == {"image1.image_data": "2.000000", "image2.image_data": "2.000000"}

    def test_lightning_autowms_empty_getcapabilities(self):
        """A file without discharges still has the event variables and the time"""
        env = make_adaguc_autoresource_env()
        layer_names, root = get_layer_names(env, f"source={EMPTY_SOURCE}&SERVICE=WMS&REQUEST=GetCapabilities")
        assert {"discharge1.event_type", "discharge1.number_of_discharges", "image1.image_data"} <= layer_names
        for layer in root.findall(".//wms:Layer", WMS_NS):
            if layer.findtext("wms:Name", namespaces=WMS_NS) == "discharge1.event_type":
                assert layer.find("wms:Dimension[@name='time']", WMS_NS).text == TIME

    @pytest.mark.parametrize(
        ("lat", "lon"),
        [
            (0.0, 0.0),  # The placeholder entry
            (52.5882, 7.3273),  # Where the file with discharges has a ground stroke
        ],
    )
    def test_lightning_autowms_empty_getfeatureinfo_no_events(self, lat, lon):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "discharge1.event_type,discharge1.number_of_discharges", lat, lon, source=EMPTY_SOURCE)
        assert values == {"discharge1.event_type": "nodata", "discharge1.number_of_discharges": "nodata"}

    @pytest.mark.parametrize("bbox", ["-1,-1,1,1", "6.85,52.3,7.45,53.9"], ids=["placeholder", "netherlands"])
    def test_lightning_autowms_empty_getmap_draws_nothing(self, bbox):
        """No lightning is drawn, not at the placeholder entry either"""
        env = make_adaguc_autoresource_env()
        status, data, _ = AdagucTestTools().runADAGUCServer(
            f"source={EMPTY_SOURCE}&SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=discharge1.event_type&STYLES="
            f"&SRS=EPSG:4326&BBOX={bbox}&WIDTH=200&HEIGHT=200&FORMAT=image/png32&TRANSPARENT=TRUE&time={TIME}",
            env=env,
        )
        assert status == 0
        image = Image.open(io.BytesIO(data)).convert("RGBA")
        assert image.getextrema()[3] == (0, 0), "Expected a fully transparent image"

    def test_lightning_autowms_empty_getfeatureinfo_grid(self):
        env = make_adaguc_autoresource_env()
        values = get_feature_info(env, "image1.image_data,image2.image_data", 52.5882, 7.3273, source=EMPTY_SOURCE)
        assert values == {"image1.image_data": "0.000000", "image2.image_data": "0.000000"}
