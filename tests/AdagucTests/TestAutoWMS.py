"""
Tests SERVICE=AUTOWMS&REQUEST=GETFILES: the listing of the datasets and of the directories of <AutoResource>, on disk and on
S3, and that what is listed can be opened with source=.

S3 is a small server in this file that serves a directory as a bucket: it lists keys (ListObjectsV2) and returns objects.
"""

import json
import os
import shutil
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit
from xml.sax.saxutils import escape

import pytest
from adaguc.AdagucTestTools import AdagucTestTools

ADAGUC_PATH = os.environ["ADAGUC_PATH"]
ZARR_STORE = Path(ADAGUC_PATH) / "data/datasets/zarr/consolidated_zstd.zarr"
ONLINE_RESOURCE = "http://localhost:8080/adagucserver?"
BUCKET = "testbucket"
# AdagucTestTools gives the HTTP status that belongs to the exit code of adaguc-server
NOT_FOUND = 404
UNPROCESSABLE = 422

CONFIG = """<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
  <TempDir value="{{ADAGUC_TMP}}"/>
  <Path value="{{ADAGUC_PATH}}/data"/>
  <DataBase parameters="{{ADAGUC_DB}}"/>
  <WMS>
    <Title>ADAGUC WMS Service</Title>
    <Abstract>AutoWMS test</Abstract>
    <RootLayer>
      <Title>Root Layer Title</Title>
      <Abstract>Root Layer Abstract</Abstract>
    </RootLayer>
  </WMS>
  <Include location="{{ADAGUC_PATH}}/data/config/includes/WMS.include.xml"/>
  <WCS>
    <Title>ADAGUC WCS Service</Title>
  </WCS>
  <Include location="{{ADAGUC_PATH}}/data/config/includes/WCSFormat.include.xml"/>
  <Include location="{{ADAGUC_PATH}}/data/config/includes/Projection.include.xml"/>
  <Include location="{{ADAGUC_PATH}}/data/config/includes/DefaultStyles.include.xml"/>
  <AutoResource enableautoopendap="false" enablelocalfile="{enablelocalfile}">
    {dirs}
  </AutoResource>
  {datasets}
  <S3BucketList location="{{ADAGUC_DATASET_DIR}}/buckets"/>
</Configuration>
"""


class FakeS3Handler(BaseHTTPRequestHandler):
    """Serves the directory `root` of the server as buckets: /<bucket>?list-type=2&... lists, /<bucket>/<key> is an object"""

    def log_message(self, format, *args):  # pylint: disable=redefined-builtin
        pass

    def do_HEAD(self):  # pylint: disable=invalid-name
        self.answer(with_body=False)

    def do_GET(self):  # pylint: disable=invalid-name
        self.answer(with_body=True)

    def answer(self, with_body: bool):
        url = urlsplit(self.path)
        query = parse_qs(url.query, keep_blank_values=True)
        self.server.requests.append(self.path)
        if "list-type" in query:
            body = self.list_objects(unquote(url.path).strip("/"), query).encode()
            content_type = "application/xml"
        else:
            file = self.server.root / unquote(url.path).lstrip("/")
            if ".." in file.parts or not file.is_file():
                self.send_error(404)
                return
            body = file.read_bytes()
            content_type = "application/octet-stream"
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if with_body:
            self.wfile.write(body)

    def list_objects(self, bucket: str, query: dict) -> str:
        """ListObjectsV2 with delimiter /, in pages of two keys to test paging"""
        prefix = query.get("prefix", [""])[0]
        directory = self.server.root / bucket / prefix
        keys = []
        if directory.is_dir() and (prefix == "" or prefix.endswith("/")):
            keys = sorted(prefix + entry.name + ("/" if entry.is_dir() else "") for entry in directory.iterdir())
        start = int(query.get("continuation-token", ["0"])[0])
        page, rest = keys[start : start + 2], keys[start + 2 :]
        xml = "<?xml version='1.0' encoding='UTF-8'?><ListBucketResult>"
        xml += f"<Name>{bucket}</Name><Prefix>{escape(prefix)}</Prefix><IsTruncated>{'true' if rest else 'false'}</IsTruncated>"
        if rest:
            xml += f"<NextContinuationToken>{start + 2}</NextContinuationToken>"
        for key in page:
            if key.endswith("/"):
                xml += f"<CommonPrefixes><Prefix>{escape(key)}</Prefix></CommonPrefixes>"
            else:
                xml += f"<Contents><Key>{escape(key)}</Key></Contents>"
        return xml + "</ListBucketResult>"


@pytest.fixture(name="tree")
def fixture_tree(tmp_path: Path) -> Path:
    """Directories with data and datasets: data, more_data, datasets, hidden_datasets and the buckets of S3 in s3"""
    data = tmp_path / "data"
    (data / "sub" / "deeper").mkdir(parents=True)
    (data / ".hidden").mkdir()
    (data / "sub" / ".hidden.zarr").mkdir()
    (data / "b_file.nc").write_bytes(b"")
    (data / "A_file.H5").write_bytes(b"")
    (data / "notes.txt").write_bytes(b"")
    (data / "with space.csv").write_bytes(b"")
    shutil.copytree(ZARR_STORE, data / "sub" / "radar.zarr")
    (data / "sub" / "UPPER.ZARR").mkdir()
    shutil.copy(Path(ADAGUC_PATH) / "data/datasets/testdata.nc", data / "sub" / "testdata.nc")

    (tmp_path / "more_data").mkdir()
    (tmp_path / "more_data" / "other.geojson").write_bytes(b"")
    (tmp_path / "outside").mkdir()
    (tmp_path / "outside" / "secret.nc").write_bytes(b"")
    (data / "link_to_outside").symlink_to(tmp_path / "outside")

    (tmp_path / "datasets").mkdir()
    (tmp_path / "datasets" / "zebra.xml").write_text("<Configuration/>")
    (tmp_path / "datasets" / "Alpha.xml").write_text("<Configuration/>")
    (tmp_path / "datasets" / "UPPER.XML").write_text("<Configuration/>")
    (tmp_path / "datasets" / "readme.txt").write_text("")
    (tmp_path / "hidden_datasets").mkdir()
    (tmp_path / "hidden_datasets" / "internal.xml").write_text("<Configuration/>")

    # The datasets in the bucket: one that is also on disk, and one with a layer of a store in the bucket
    config = tmp_path / "s3" / BUCKET / "config"
    config.mkdir(parents=True)
    (config / "zebra.xml").write_text("<Configuration/>")
    (config / "notes.txt").write_text("")
    (config / ".hidden.xml").write_text("<Configuration/>")
    (config / "sub").mkdir()
    (config / "sub" / "deeper.xml").write_text("<Configuration/>")
    (config / "includes").mkdir()
    (config / "includes" / "styles.xml").write_text(
        '<Configuration><Style name="style_from_bucket"><Legend fixedclasses="true">rainbow</Legend><Min>-30</Min><Max>30</Max>'
        "<RenderMethod>nearest</RenderMethod></Style></Configuration>"
    )

    stores = tmp_path / "s3" / BUCKET / "stores"
    shutil.copytree(ZARR_STORE, stores / "radar.zarr")
    shutil.copytree(ZARR_STORE, stores / "2024" / "05" / "radar_20240528.zarr")
    (stores / "another.zarr").mkdir()
    (stores / "empty_dir").mkdir()
    (stores / ".hidden").mkdir()
    (stores / "file.txt").write_text("")
    return tmp_path


@pytest.fixture(name="s3")
def fixture_s3(tree: Path):
    """The address of a server that serves the directory s3 of the tree as S3"""
    server = ThreadingHTTPServer(("127.0.0.1", 0), FakeS3Handler)
    server.root = tree / "s3"
    server.requests = []
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    yield server
    server.shutdown()
    server.server_close()


def write_config(tree: Path, dirs: str, datasets: str = "", enablelocalfile: str = "true") -> dict:
    config = tree / "adaguc.autowms.xml"
    config.write_text(CONFIG.format(dirs=dirs, datasets=datasets, enablelocalfile=enablelocalfile))
    AdagucTestTools().cleanTempDir()
    return {"ADAGUC_CONFIG": str(config), "ADAGUC_ONLINERESOURCE": ONLINE_RESOURCE}


def default_config(tree: Path, s3=None) -> dict:
    dirs = f"""
        <Dir name="adaguc::data" basedir="{tree}/data" prefix="{tree}/data/"/>
        <Dir basedir="{tree}/more_data/" prefix="{tree}/more_data/"/>
    """
    if s3 is not None:
        dirs += f'<Dir name="bucket" basedir="http://127.0.0.1:{s3.server_port}/{BUCKET}/stores/#mode=zarr,s3"/>'
    datasets = f"""
        <Dataset enabled="true" location="{tree}/datasets"/>
        <Dataset enabled="true" location="{tree}/hidden_datasets" hidden="true"/>
    """
    return write_config(tree, dirs, datasets)


BUCKET_DATASET = """<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
  <!-- A style from a file in the bucket -->
  <Include location="http://127.0.0.1:{port}/{bucket}/config/includes/styles.xml#mode=s3"/>
  <Layer type="database">
    <Name>radar_from_bucket</Name>
    <Variable>reflectivity</Variable>
    <FilePath filter="">http://127.0.0.1:{port}/{bucket}/stores/radar.zarr#mode=zarr,s3</FilePath>
    <Styles>style_from_bucket</Styles>
    <Dimension name="time" units="ISO8601" interval="PT5M" default="min">time</Dimension>
    <Dimension name="z" units="km" default="min">elevation</Dimension>
  </Layer>
</Configuration>
"""


def bucket_config(tree: Path, s3) -> dict:
    """The datasets and the data are both in the bucket, and there are datasets on disk too"""
    address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
    (tree / "s3" / BUCKET / "config" / "radar_dataset.xml").write_text(BUCKET_DATASET.format(port=s3.server_port, bucket=BUCKET))
    dirs = f'<Dir name="adaguc::data" basedir="{address}/stores/#mode=zarr,s3"/>'
    datasets = f"""
        <Dataset enabled="true" location="{address}/config/#mode=s3"/>
        <Dataset enabled="true" location="{tree}/datasets"/>
    """
    return write_config(tree, dirs, datasets)


def run(env: dict, query: str):
    status, data, headers = AdagucTestTools().runADAGUCServer(query, env=env, showLogOnError=False)
    return status, data.getvalue() if hasattr(data, "getvalue") else data, headers


def get_files(env: dict, path: str) -> list[dict]:
    status, data, headers = run(env, f"service=autowms&request=getfiles&path={path}")
    assert status == 0
    assert "Content-Type:application/json" in headers
    return json.loads(data)["result"]


def directory(path: str) -> dict:
    return {"path": path, "name": path.rsplit("/", 1)[-1], "leaf": False}


def file(path: str, source: str) -> dict:
    return {"path": path, "adaguc": f"{ONLINE_RESOURCE}source={source}&", "name": path.rsplit("/", 1)[-1], "leaf": True}


class TestAutoWMS:
    def test_top_level_lists_the_datasets_and_each_dir(self, tree: Path, s3):
        # A Dir without name is named after the last part of its basedir
        assert get_files(default_config(tree, s3), "") == [
            directory("/adaguc::datasets"),
            directory("/adaguc::data"),
            directory("/more_data"),
            directory("/bucket"),
        ]

    def test_top_level_without_datasets_and_autoresource(self, tree: Path):
        env = write_config(tree, f'<Dir basedir="{tree}/data" prefix="{tree}/data/"/>', enablelocalfile="false")
        assert get_files(env, "") == []
        status, _, _ = run(env, "service=autowms&request=getfiles&path=/data")
        assert status == NOT_FOUND

    def test_dirs_with_the_same_name_get_a_number(self, tree: Path):
        dirs = f"""
            <Dir basedir="{tree}/data" prefix="{tree}/data/"/>
            <Dir name="data" basedir="{tree}/more_data" prefix="{tree}/more_data/"/>
        """
        env = write_config(tree, dirs)
        assert get_files(env, "") == [directory("/data"), directory("/data-2")]
        assert get_files(env, "/data-2") == [file("/data-2/other.geojson", "other.geojson")]

    def test_datasets_are_listed_by_name(self, tree: Path):
        # Not the datasets of a hidden Dataset, and only .xml files: a dataset is served from <name>.xml
        assert get_files(default_config(tree), "/adaguc::datasets") == [
            {"path": "/adaguc::datasets/Alpha.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=Alpha&", "name": "Alpha", "leaf": True},
            {"path": "/adaguc::datasets/zebra.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=zebra&", "name": "zebra", "leaf": True},
        ]

    def test_directory_lists_directories_first_and_only_files_that_can_be_read(self, tree: Path):
        assert get_files(default_config(tree), "/adaguc::data") == [
            directory("/adaguc::data/link_to_outside"),
            directory("/adaguc::data/sub"),
            file("/adaguc::data/A_file.H5", "A_file.H5"),
            file("/adaguc::data/b_file.nc", "b_file.nc"),
            file("/adaguc::data/with space.csv", "with+space.csv"),
        ]

    @pytest.mark.parametrize("path", ["/adaguc::data/sub", "adaguc::data/sub/", "/adaguc::data//sub//"])
    def test_subdirectory_lists_zarr_stores_as_files(self, tree: Path, path: str):
        assert get_files(default_config(tree), path) == [
            directory("/adaguc::data/sub/deeper"),
            file("/adaguc::data/sub/radar.zarr", "sub%2Fradar.zarr"),
            file("/adaguc::data/sub/testdata.nc", "sub%2Ftestdata.nc"),
            file("/adaguc::data/sub/UPPER.ZARR", "sub%2FUPPER.ZARR"),
        ]
        assert get_files(default_config(tree), "/adaguc::data/sub/deeper") == []

    @pytest.mark.parametrize(
        ("query", "expected_status"),
        [
            ("service=autowms&request=getfiles&path=/adaguc::data/../outside", UNPROCESSABLE),
            ("service=autowms&request=getfiles&path=/adaguc::data/%2E%2E/outside", UNPROCESSABLE),
            # A symbolic link does not lead out of the basedir either
            ("service=autowms&request=getfiles&path=/adaguc::data/link_to_outside", UNPROCESSABLE),
            ("service=autowms&request=getfiles&path=/adaguc::data/sub;ls", UNPROCESSABLE),
            ("service=autowms&request=getfiles&path=/adaguc::data/does_not_exist", NOT_FOUND),
            ("service=autowms&request=getfiles&path=/adaguc::data/b_file.nc", NOT_FOUND),
            ("service=autowms&request=getfiles&path=/unknown", NOT_FOUND),
            ("service=autowms&request=getfiles&path=/outside", NOT_FOUND),
            ("service=autowms&request=getfiles", UNPROCESSABLE),
            ("service=autowms&request=other&path=", UNPROCESSABLE),
            ("service=autowms&path=", UNPROCESSABLE),
        ],
    )
    def test_wrong_requests_are_refused(self, tree: Path, query: str, expected_status: int):
        status, data, _ = run(default_config(tree), query)
        assert status == expected_status
        assert b"secret.nc" not in data

    def test_listed_file_and_store_on_disk_can_be_opened(self, tree: Path):
        env = default_config(tree)
        for entry, layer in (("testdata.nc", "testdata"), ("radar.zarr", "reflectivity")):
            listed = next(item for item in get_files(env, "/adaguc::data/sub") if item["name"] == entry)
            status, data, _ = run(env, listed["adaguc"].split("?", 1)[1] + "service=WMS&request=GetCapabilities")
            assert status == 0
            assert f"<Name>{layer}</Name>".encode() in data

    def test_bucket_lists_stores_and_subdirectories(self, tree: Path, s3):
        env = default_config(tree, s3)
        # Hidden names and objects that are not in a store are not listed
        assert get_files(env, "/bucket") == [
            directory("/bucket/2024"),
            directory("/bucket/empty_dir"),
            file("/bucket/another.zarr", "bucket%2Fanother.zarr"),
            file("/bucket/radar.zarr", "bucket%2Fradar.zarr"),
        ]
        assert get_files(env, "/bucket/2024") == [directory("/bucket/2024/05")]
        # The stores of a Dir with a name are given with that name in front
        assert get_files(env, "/bucket/2024/05/") == [file("/bucket/2024/05/radar_20240528.zarr", "bucket%2F2024%2F05%2Fradar_20240528.zarr")]
        assert get_files(env, "/bucket/empty_dir") == []
        assert get_files(env, "/bucket/does_not_exist") == []

    def test_bucket_that_cannot_be_listed_gives_an_error(self, tree: Path):
        env = write_config(tree, '<Dir name="bucket" basedir="http://127.0.0.1:9/nothing/#mode=zarr,s3"/>')
        assert get_files(env, "") == [directory("/bucket")]
        _, data, headers = run(env, "service=autowms&request=getfiles&path=/bucket")
        assert "Content-Type:application/json" not in headers
        assert data == b"AutoWMS: unable to list Dir [bucket]\n"

    def test_listed_store_in_a_bucket_can_be_opened(self, tree: Path, s3):
        env = default_config(tree, s3)
        listed = get_files(env, "/bucket/2024/05")[0]
        query = listed["adaguc"].split("?", 1)[1]
        status, data, _ = run(env, query + "service=WMS&request=GetCapabilities")
        assert status == 0
        assert b"<Name>reflectivity</Name>" in data

        getmap = "service=WMS&version=1.3.0&request=GetMap&layers=reflectivity&width=200&height=160&crs=EPSG%3A4326&bbox=49.5,1.5,56.5,10.5&styles=&format=image/png"
        status, from_bucket, _ = run(env, query + getmap)
        assert status == 0
        status, from_disk, _ = run(env, "source=sub%2Fradar.zarr&" + getmap)
        assert status == 0
        assert from_bucket[:8] == b"\x89PNG\r\n\x1a\n"
        assert from_bucket == from_disk

    def test_store_is_opened_from_the_first_bucket_directory_without_name_that_has_it(self, tree: Path, s3):
        shutil.copytree(ZARR_STORE, tree / "s3" / BUCKET / "more_stores" / "only_here.zarr")
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        dirs = f"""
            <Dir basedir="{address}/stores/#mode=zarr,s3"/>
            <Dir basedir="{address}/more_stores/#mode=zarr,s3"/>
        """
        env = write_config(tree, dirs)
        assert get_files(env, "") == [directory("/stores"), directory("/more_stores")]
        assert get_files(env, "/more_stores") == [file("/more_stores/only_here.zarr", "only_here.zarr")]
        for source, directory_of_store in (("only_here.zarr", "more_stores"), ("radar.zarr", "stores")):
            s3.requests.clear()
            status, data, _ = run(env, f"source={source}&service=WMS&request=GetCapabilities")
            assert status == 0
            assert b"<Name>reflectivity</Name>" in data
            assert f"/{BUCKET}/{directory_of_store}/{source}/.zmetadata" in s3.requests
        # A store that is in neither is not opened
        _, data, _ = run(env, "source=nowhere.zarr&service=WMS&request=GetCapabilities")
        assert b"ServiceException" in data

    def test_hidden_dir_is_not_listed_but_can_be_opened(self, tree: Path):
        dirs = f"""
            <Dir basedir="{tree}/data" prefix="{tree}/data/" hidden="true"/>
            <Dir basedir="{tree}/more_data" prefix="{tree}/more_data/"/>
        """
        env = write_config(tree, dirs)
        assert get_files(env, "") == [directory("/more_data")]
        status, _, _ = run(env, "service=autowms&request=getfiles&path=/data")
        assert status == NOT_FOUND
        status, data, _ = run(env, "source=sub%2Ftestdata.nc&service=WMS&request=GetCapabilities")
        assert status == 0
        assert b"<Name>testdata</Name>" in data

    @pytest.mark.parametrize("path", ["/adaguc::data/.hidden", "/adaguc::data/sub/.hidden.zarr", "/adaguc::data/./sub", "/bucket/.hidden", "/bucket/2024/.hidden/x"])
    def test_hidden_directories_cannot_be_listed_by_asking_for_them(self, tree: Path, s3, path: str):
        (tree / "data" / ".hidden" / "secret.nc").write_bytes(b"")
        status, data, _ = run(default_config(tree, s3), f"service=autowms&request=getfiles&path={path}")
        assert status == NOT_FOUND
        assert b"secret" not in data
        assert not any("hidden" in request for request in s3.requests)

    def test_errors_do_not_repeat_the_request(self, tree: Path):
        for path in ("/<script>alert(1)</script>", "/adaguc::data/<script>", "/adaguc::data/no_such_dir_xyz"):
            _, data, _ = run(default_config(tree), f"service=autowms&request=getfiles&path={path}")
            assert b"script" not in data and b"no_such_dir_xyz" not in data

    def test_s3_errors_do_not_reach_the_client(self, tree: Path, s3):
        """What S3 answers can hold the access key id, and the listing does not tell where the bucket is"""

        class Denied(FakeS3Handler):
            def answer(self, with_body: bool):
                body = b"<Error><Code>SignatureDoesNotMatch</Code><AWSAccessKeyId>AKIATESTKEYID</AWSAccessKeyId><StringToSign>signed-text</StringToSign></Error>"
                self.send_response(403)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                if with_body:
                    self.wfile.write(body)

        s3.RequestHandlerClass = Denied
        env = default_config(tree, s3)
        _, data, headers = run(env, "service=autowms&request=getfiles&path=/bucket")
        assert "Content-Type:application/json" not in headers
        assert data == b"AutoWMS: unable to list Dir [bucket]\n"
        _, data, _ = run(env, "source=bucket%2Fradar.zarr&service=WMS&request=GetCapabilities")
        assert b"ServiceException" in data and b"HTTP status 403" in data
        assert b"AKIATESTKEYID" not in data and b"signed-text" not in data

    def test_source_cannot_be_in_a_directory_that_starts_like_the_basedir(self, tree: Path):
        # With a prefix above the basedir, data_private is not inside data
        (tree / "data_private").mkdir()
        shutil.copy(Path(ADAGUC_PATH) / "data/datasets/testdata.nc", tree / "data_private" / "testdata.nc")
        env = write_config(tree, f'<Dir basedir="{tree}/data" prefix="{tree}/"/>')
        status, data, _ = run(env, "source=data%2Fsub%2Ftestdata.nc&service=WMS&request=GetCapabilities")
        assert status == 0 and b"<Name>testdata</Name>" in data
        _, data, _ = run(env, "source=data_private%2Ftestdata.nc&service=WMS&request=GetCapabilities")
        assert b"<Name>testdata</Name>" not in data

    def test_datasets_and_data_in_a_bucket_are_the_top_level_directories(self, tree: Path, s3):
        env = bucket_config(tree, s3)
        assert get_files(env, "") == [directory("/adaguc::datasets"), directory("/adaguc::data")]
        # The .xml files directly in the directory of the bucket, and those on disk. zebra is in both and listed once.
        assert get_files(env, "/adaguc::datasets") == [
            {"path": "/adaguc::datasets/Alpha.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=Alpha&", "name": "Alpha", "leaf": True},
            {"path": "/adaguc::datasets/radar_dataset.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=radar_dataset&", "name": "radar_dataset", "leaf": True},
            {"path": "/adaguc::datasets/zebra.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=zebra&", "name": "zebra", "leaf": True},
        ]
        assert [entry["name"] for entry in get_files(env, "/adaguc::data")] == ["2024", "empty_dir", "another.zarr", "radar.zarr"]

    def test_dataset_in_a_bucket_is_scanned_and_served(self, tree: Path, s3):
        env = bucket_config(tree, s3)
        AdagucTestTools().cleanPostgres()
        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", env["ADAGUC_CONFIG"] + ",radar_dataset"], env=env, isCGI=False, showLogOnError=False)
        assert status == 0, data
        assert f"/{BUCKET}/config/radar_dataset.xml" in s3.requests

        listed = next(entry for entry in get_files(env, "/adaguc::datasets") if entry["name"] == "radar_dataset")
        query = listed["adaguc"].split("?", 1)[1]
        status, data, _ = run(env, query + "service=WMS&request=GetCapabilities")
        assert status == 0
        assert b"<Name>radar_from_bucket</Name>" in data
        # The style of the file that the dataset includes from the bucket
        assert b"<Name>style_from_bucket/nearest</Name>" in data or b"<Name>style_from_bucket</Name>" in data
        assert f"/{BUCKET}/config/includes/styles.xml" in s3.requests

        getmap = "service=WMS&version=1.3.0&request=GetMap&width=200&height=160&crs=EPSG%3A4326&bbox=49.5,1.5,56.5,10.5&styles=&format=image/png"
        status, from_dataset, _ = run(env, query + getmap + "&layers=radar_from_bucket")
        assert status == 0
        assert from_dataset[:8] == b"\x89PNG\r\n\x1a\n"

    def test_all_datasets_are_found_for_the_layer_metadata(self, tree: Path, s3):
        """--updatelayermetadata goes through the datasets of all Dataset directories, also those in a bucket"""
        env = bucket_config(tree, s3)
        AdagucTestTools().cleanPostgres()
        AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", env["ADAGUC_CONFIG"] + ",radar_dataset"], env=env, isCGI=False, showLogOnError=False)
        s3.requests.clear()
        AdagucTestTools().runADAGUCServer(args=["--updatelayermetadata"], env=env, isCGI=False, showLogOnError=False)
        assert any(request.startswith(f"/{BUCKET}?") and "prefix=config%2F" in request for request in s3.requests)
        assert f"/{BUCKET}/config/radar_dataset.xml" in s3.requests

    @pytest.mark.parametrize("dataset", ["does_not_exist", "sub/deeper", "sub%2Fdeeper", "..%2Fstores%2Fradar", ".hidden", "notes.txt", "radar_dataset.xml"])
    def test_dataset_that_is_not_in_the_bucket_directory_is_not_found(self, tree: Path, s3, dataset: str):
        env = bucket_config(tree, s3)
        status, data, _ = run(env, f"dataset={dataset}&service=WMS&request=GetCapabilities")
        # Not found, or refused as an invalid name: the server then answers without the dataset
        assert status == (0 if ".." in dataset else NOT_FOUND)
        assert b"radar_from_bucket" not in data
        # Only names directly in the directory with datasets are asked for
        assert all(request.startswith(f"/{BUCKET}/config/") and request.count("/") == 3 for request in s3.requests)

    def test_s3_errors_of_datasets_do_not_reach_the_client(self, tree: Path, s3):
        env = bucket_config(tree, s3)

        class Denied(FakeS3Handler):
            def answer(self, with_body: bool):
                body = b"<Error><Code>SignatureDoesNotMatch</Code><AWSAccessKeyId>AKIATESTKEYID</AWSAccessKeyId></Error>"
                self.send_response(403)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                if with_body:
                    self.wfile.write(body)

        s3.RequestHandlerClass = Denied
        # The datasets on disk are still listed
        assert [entry["name"] for entry in get_files(env, "/adaguc::datasets")] == ["Alpha", "zebra"]
        _, data, _ = run(env, "dataset=radar_dataset&service=WMS&request=GetCapabilities")
        assert b"AKIATESTKEYID" not in data and b"127.0.0.1" not in data

    def test_several_buckets_are_top_level_directories_with_their_own_datasets_and_data(self, tree: Path, s3):
        """Each bucket has its datasets in adaguc::datasets and its data in adaguc::data, below a folder with its name"""
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        # The second "bucket" has a store at the same path as the first, and another dataset
        shutil.copytree(ZARR_STORE, tree / "s3" / BUCKET / "other_stores" / "radar.zarr")
        (tree / "s3" / BUCKET / "other_config").mkdir()
        (tree / "s3" / BUCKET / "other_config" / "other_dataset.xml").write_text("<Configuration/>")
        dirs = f"""
            <Dir name="first/adaguc::data" basedir="{address}/stores/#mode=zarr,s3"/>
            <Dir name="/second//adaguc::data/" basedir="{address}/other_stores/#mode=zarr,s3"/>
            <Dir name="adaguc::data" basedir="{tree}/data" prefix="{tree}/data/"/>
        """
        datasets = f"""
            <Dataset name="first/adaguc::datasets" enabled="true" location="{address}/config/#mode=s3"/>
            <Dataset name="second/adaguc::datasets" enabled="true" location="{address}/other_config/#mode=s3"/>
            <Dataset enabled="true" location="{tree}/datasets"/>
        """
        env = write_config(tree, dirs, datasets)
        assert get_files(env, "") == [directory("/first"), directory("/second"), directory("/adaguc::datasets"), directory("/adaguc::data")]
        for bucket in ("first", "second"):
            assert get_files(env, f"/{bucket}") == [directory(f"/{bucket}/adaguc::datasets"), directory(f"/{bucket}/adaguc::data")]
        assert [entry["path"] for entry in get_files(env, "/first/adaguc::datasets")] == ["/first/adaguc::datasets/zebra.xml"]
        assert get_files(env, "/second/adaguc::datasets") == [
            {"path": "/second/adaguc::datasets/other_dataset.xml", "adaguc": f"{ONLINE_RESOURCE}dataset=second%2Fother_dataset&", "name": "other_dataset", "leaf": True}
        ]
        assert [entry["name"] for entry in get_files(env, "/adaguc::datasets")] == ["Alpha", "zebra"]
        assert [entry["name"] for entry in get_files(env, "/first/adaguc::data/2024")] == ["05"]

        # The same store name in both: each is opened from its own bucket
        listed = get_files(env, "/second/adaguc::data")
        assert listed == [file("/second/adaguc::data/radar.zarr", "second%2Fadaguc%3A%3Adata%2Fradar.zarr")]
        for bucket, directory_of_store in (("first", "stores"), ("second", "other_stores")):
            s3.requests.clear()
            status, data, _ = run(env, f"source={bucket}%2Fadaguc%3A%3Adata%2Fradar.zarr&service=WMS&request=GetCapabilities")
            assert status == 0
            assert b"<Name>reflectivity</Name>" in data
            assert f"/{BUCKET}/{directory_of_store}/radar.zarr/.zmetadata" in s3.requests
            assert not any(request.startswith(f"/{BUCKET}/{'other_stores' if bucket == 'first' else 'stores'}/") for request in s3.requests)

        for path in ("/third", "/first/other", "/first/adaguc::dat", "/firs"):
            status, _, _ = run(env, f"service=autowms&request=getfiles&path={path}")
            assert status == NOT_FOUND

    def test_datasets_with_the_same_name_in_several_buckets_are_told_apart_by_their_folder(self, tree: Path, s3):
        """dataset=<folder>/<name> is the dataset of the Dataset in that folder, and is scanned and served under that name"""
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        for bucket in ("first", "second"):
            config = tree / "s3" / BUCKET / f"{bucket}_config"
            config.mkdir()
            dataset = BUCKET_DATASET.format(port=s3.server_port, bucket=BUCKET).replace("radar_from_bucket", f"radar_of_{bucket}")
            (config / "radar_dataset.xml").write_text(dataset)
        datasets = f"""
            <Dataset name="first/adaguc::datasets" enabled="true" location="{address}/first_config/#mode=s3"/>
            <Dataset name="second/adaguc::datasets" enabled="true" location="{address}/second_config/#mode=s3"/>
            <Dataset enabled="true" location="{tree}/datasets"/>
        """
        env = write_config(tree, "", datasets)
        AdagucTestTools().cleanPostgres()

        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--listdatasets", "--config", env["ADAGUC_CONFIG"]], env=env, isCGI=False, showLogOnError=False)
        assert status == 0
        assert data.decode().split() == ["first/radar_dataset.xml", "second/radar_dataset.xml", "Alpha.xml", "zebra.xml"]

        for bucket in ("first", "second"):
            listed = get_files(env, f"/{bucket}/adaguc::datasets")
            assert [entry["adaguc"] for entry in listed] == [f"{ONLINE_RESOURCE}dataset={bucket}%2Fradar_dataset&"]
            # Scanned like scan.sh does, with the name that --listdatasets gives
            s3.requests.clear()
            status, data, _ = AdagucTestTools().runADAGUCServer(
                args=["--updatedb", "--config", env["ADAGUC_CONFIG"] + f",{bucket}/radar_dataset.xml"], env=env, isCGI=False, showLogOnError=False
            )
            assert status == 0, data
            assert f"/{BUCKET}/{bucket}_config/radar_dataset.xml" in s3.requests
            other = "second" if bucket == "first" else "first"
            assert not any(request.startswith(f"/{BUCKET}/{other}_config/") for request in s3.requests)

        for bucket in ("first", "second"):
            query = f"dataset={bucket}%2Fradar_dataset&"
            status, data, _ = run(env, query + "service=WMS&request=GetCapabilities")
            assert status == 0
            assert f"<Name>radar_of_{bucket}</Name>".encode() in data
            # The links in the capabilities keep the folder
            assert f"DATASET={bucket}/radar_dataset&amp;".encode() in data
            getmap = f"service=WMS&version=1.3.0&request=GetMap&layers=radar_of_{bucket}&width=200&height=160&crs=EPSG%3A4326&bbox=49.5,1.5,56.5,10.5&styles=&format=image/png"
            status, image, _ = run(env, query + getmap)
            assert status == 0
            assert image[:8] == b"\x89PNG\r\n\x1a\n"

        # Without folder it is the first one that has it
        s3.requests.clear()
        status, _, _ = run(env, "dataset=radar_dataset&service=WMS&request=GetCapabilities")
        assert status == 0
        assert f"/{BUCKET}/first_config/radar_dataset.xml" in s3.requests and f"/{BUCKET}/second_config/radar_dataset.xml" not in s3.requests
        # A dataset is only looked for in its own folder
        for dataset in ("second%2Fzebra", "third%2Fradar_dataset", "first%2Fadaguc::datasets%2Fradar_dataset"):
            status, _, _ = run(env, f"dataset={dataset}&service=WMS&request=GetCapabilities")
            assert status == NOT_FOUND

    def test_s3bucket_files_in_the_bucket_list_are_top_level_directories(self, tree: Path, s3):
        """A S3Bucket is a bucket with datasets (configpath) and Zarr stores (datapath), from a file in the bucket list, named after that file"""
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        (tree / "s3" / BUCKET / "config" / "radar_dataset.xml").write_text(BUCKET_DATASET.format(port=s3.server_port, bucket=BUCKET))
        shutil.copytree(ZARR_STORE, tree / "s3" / BUCKET / "data" / "sub" / "radar.zarr")
        bucket_list = tree / "datasets" / "buckets"
        bucket_list.mkdir()
        # Named after its file: a name in the file is not used, and neither is a second bucket
        (bucket_list / "b_other.xml").write_text(
            f'<Configuration><S3Bucket name="otherbucket" location="{address}/" configpath="other_config" datapath="/stores/"/>'
            f'<S3Bucket name="second" location="{address}"/></Configuration>'
        )
        # With config and data as paths. Other elements in the file are not read.
        (bucket_list / "a_mybucket.xml").write_text(
            f'<Configuration><S3Bucket location="{address}"/><Dataset enabled="true" location="{tree}/hidden_datasets"/>'
            f'<AutoResource enableautoopendap="false" enablelocalfile="true"><Dir basedir="{tree}/outside" prefix="{tree}/outside/"/></AutoResource></Configuration>'
        )
        (bucket_list / "notes.txt").write_text("not a bucket")
        (bucket_list / "broken.xml").write_text("<Configuration><S3Bucket")
        (bucket_list / "c_no_location.xml").write_text('<Configuration><S3Bucket location="/data/on/disk"/></Configuration>')
        # Not the name of a bucket, and a hidden file
        (bucket_list / "d other.xml").write_text(f'<Configuration><S3Bucket location="{address}"/></Configuration>')
        (bucket_list / ".e_hidden.xml").write_text(f'<Configuration><S3Bucket location="{address}"/></Configuration>')
        dirs = f'<Dir name="adaguc::data" basedir="{tree}/data" prefix="{tree}/data/"/>'
        datasets = f'<Dataset enabled="true" location="{tree}/datasets"/>'
        env = {**write_config(tree, dirs, datasets), "ADAGUC_DATASET_DIR": str(tree / "datasets")}

        assert get_files(env, "") == [directory("/adaguc::datasets"), directory("/a_mybucket"), directory("/b_other"), directory("/adaguc::data")]
        assert get_files(env, "/a_mybucket") == [directory("/a_mybucket/adaguc::datasets"), directory("/a_mybucket/adaguc::data")]
        assert [entry["adaguc"] for entry in get_files(env, "/a_mybucket/adaguc::datasets")] == [f"{ONLINE_RESOURCE}dataset=a_mybucket%2Fradar_dataset&", f"{ONLINE_RESOURCE}dataset=a_mybucket%2Fzebra&"]
        assert get_files(env, "/a_mybucket/adaguc::data/sub") == [
            file("/a_mybucket/adaguc::data/sub/radar.zarr", "a_mybucket%2Fadaguc%3A%3Adata%2Fsub%2Fradar.zarr"),
        ]
        assert [entry["name"] for entry in get_files(env, "/b_other/adaguc::data")] == ["2024", "empty_dir", "another.zarr", "radar.zarr"]
        assert get_files(env, "/b_other/adaguc::datasets") == []
        # What is not a bucket of the list is not found: the name in a file, a second bucket, a file that is not a bucket
        for path in ("/otherbucket", "/second", "/broken", "/c_no_location", "/d%20other", "/.e_hidden", "/notes", "/a_mybucket.xml", "/..%2Fbuckets%2Fa_mybucket"):
            status, _, _ = run(env, f"service=autowms&request=getfiles&path={path}")
            assert status == NOT_FOUND, path
        assert [entry["name"] for entry in get_files(env, "/adaguc::datasets")] == ["Alpha", "zebra"]

        # A store and a dataset of a bucket
        status, data, _ = run(env, "source=a_mybucket%2Fadaguc%3A%3Adata%2Fsub%2Fradar.zarr&service=WMS&request=GetCapabilities")
        assert status == 0 and b"<Name>reflectivity</Name>" in data
        AdagucTestTools().cleanPostgres()
        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--listdatasets", "--config", env["ADAGUC_CONFIG"]], env=env, isCGI=False, showLogOnError=False)
        assert data.decode().split() == ["Alpha.xml", "zebra.xml", "a_mybucket/radar_dataset.xml", "a_mybucket/zebra.xml"]
        status, data, _ = AdagucTestTools().runADAGUCServer(
            args=["--updatedb", "--config", env["ADAGUC_CONFIG"] + ",a_mybucket/radar_dataset.xml"], env=env, isCGI=False, showLogOnError=False
        )
        assert status == 0, data
        status, data, _ = run(env, "dataset=a_mybucket%2Fradar_dataset&service=WMS&request=GetCapabilities")
        assert status == 0 and b"<Name>radar_from_bucket</Name>" in data

        # A dataset without the bucket is read from the first bucket that has it, after the datasets on disk
        status, data, _ = run(env, "dataset=radar_dataset&service=WMS&request=GetCapabilities")
        assert status == 0 and b"<Name>radar_from_bucket</Name>" in data
        status, _, _ = run(env, "dataset=otherbucket%2Fradar_dataset&service=WMS&request=GetCapabilities")
        assert status == NOT_FOUND

        # The file of a bucket is in a folder of the datasets, and is not a dataset itself
        for dataset in ("a_mybucket", "buckets%2Fa_mybucket", "buckets_a_mybucket"):
            status, _, _ = run(env, f"dataset={dataset}&service=WMS&request=GetCapabilities")
            assert status == NOT_FOUND, dataset

        # What else is in the file of a bucket is not used
        status, _, _ = run(env, "dataset=internal&service=WMS&request=GetCapabilities")
        assert status == NOT_FOUND
        _, data, _ = run(env, "source=secret.nc&service=WMS&request=GetCapabilities")
        assert b"ServiceException" in data

    def test_only_the_bucket_of_the_bucket_list_that_is_asked_for_is_read(self, tree: Path, s3):
        """A request reads the file of its bucket, not the directory: the other buckets are only read for what needs them all"""
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        (tree / "s3" / BUCKET / "config" / "radar_dataset.xml").write_text(BUCKET_DATASET.format(port=s3.server_port, bucket=BUCKET))
        bucket_list = tree / "datasets" / "buckets"
        bucket_list.mkdir()
        (bucket_list / "mybucket.xml").write_text(f'<Configuration><S3Bucket location="{address}" datapath="stores"/></Configuration>')
        # A bucket that cannot be read is in the log of the requests that read it
        (bucket_list / "broken.xml").write_text("<Configuration><S3Bucket")
        dirs = f'<Dir name="adaguc::data" basedir="{tree}/data" prefix="{tree}/data/"/>'
        datasets = f'<Dataset enabled="true" location="{tree}/datasets"/>'
        env = {**write_config(tree, dirs, datasets), "ADAGUC_DATASET_DIR": str(tree / "datasets")}

        def reads_all_buckets(query: str, expected_status: int = 0) -> bool:
            # The log is that of this request
            status, _, _ = run(env, query)
            assert status == expected_status, query
            return "Invalid bucket configuration" in Path(os.environ["ADAGUC_LOGFILE"]).read_text()

        # One bucket, or none
        assert not reads_all_buckets("dataset=Alpha&service=WMS&request=GetCapabilities")
        assert not reads_all_buckets("source=adaguc%3A%3Adata%2Fsub%2Fradar.zarr&service=WMS&request=GetCapabilities")
        assert not reads_all_buckets("source=mybucket%2Fadaguc%3A%3Adata%2Fradar.zarr&service=WMS&request=GetCapabilities")
        assert not reads_all_buckets("service=autowms&request=getfiles&path=/mybucket/adaguc::datasets")
        assert not reads_all_buckets("service=autowms&request=getfiles&path=/adaguc::data")
        assert not reads_all_buckets("dataset=mybucket%2Fnot_there&service=WMS&request=GetCapabilities", NOT_FOUND)
        # All: the top level, and a dataset without bucket that is not on disk
        assert reads_all_buckets("service=autowms&request=getfiles&path=")
        assert reads_all_buckets("dataset=not_there&service=WMS&request=GetCapabilities", NOT_FOUND)

    def test_s3bucket_in_the_main_configuration_without_a_folder_with_buckets(self, tree: Path, s3):
        address = f"http://127.0.0.1:{s3.server_port}/{BUCKET}"
        datasets = f"""
            <S3Bucket name="mybucket" location="{address}" configpath="config" datapath="stores"/>
            <S3Bucket name="only_data" location="{address}" configpath="" datapath="stores"/>
            <S3Bucket name="hidden_bucket" location="{address}" datapath="stores" hidden="true"/>
        """
        env = write_config(tree, "", datasets)
        assert get_files(env, "") == [directory("/mybucket"), directory("/only_data")]
        assert get_files(env, "/only_data") == [directory("/only_data/adaguc::data")]
        assert [entry["name"] for entry in get_files(env, "/mybucket/adaguc::data")] == ["2024", "empty_dir", "another.zarr", "radar.zarr"]
        # A hidden bucket is not listed, its stores are still served
        status, data, _ = run(env, "source=hidden_bucket%2Fadaguc%3A%3Adata%2Fradar.zarr&service=WMS&request=GetCapabilities")
        assert status == 0 and b"<Name>reflectivity</Name>" in data

    def test_datasets_of_all_directories_are_listed_for_scanning(self, tree: Path, s3):
        """--listdatasets gives scan.sh the datasets on disk and in buckets, each once"""
        env = bucket_config(tree, s3)
        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--listdatasets", "--config", env["ADAGUC_CONFIG"]], env=env, isCGI=False, showLogOnError=False)
        assert status == 0
        output = data.decode() if isinstance(data, bytes) else data.getvalue().decode()
        assert output.split() == ["radar_dataset.xml", "zebra.xml", "Alpha.xml"]

    @pytest.mark.parametrize(
        "source",
        ["http://127.0.0.1/other/radar.zarr", "bucket%2F..%2F..%2Fother%2Fradar.zarr", "bucket%2F2024%2F.hidden%2Fradar.zarr", "bucket%2Ffile.txt", "radar.zarr", "bucket", "bucket%2F"],
    )
    def test_source_cannot_leave_the_bucket_directory(self, tree: Path, s3, source: str):
        _, data, _ = run(default_config(tree, s3), f"source={source}&service=WMS&request=GetCapabilities")
        assert b"<Name>reflectivity</Name>" not in data
        assert b"ServiceException" in data
        # Nothing outside the directory of the Dir is requested
        assert all(request.startswith(f"/{BUCKET}/stores/") or request.startswith(f"/{BUCKET}?") for request in s3.requests)
