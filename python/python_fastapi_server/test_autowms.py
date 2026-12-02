"""
Tests the /autowms route: the listing is made by adaguc-server (SERVICE=AUTOWMS), with the default configuration that
names the directories adaguc::data and adaguc::autowms. See tests/AdagucTests/TestAutoWMS.py for the listing itself.
"""

from pathlib import Path

import pytest
from fastapi.testclient import TestClient

from main import app

BASE_URL = "http://testserver/"


@pytest.fixture(name="client")
def fixture_client(tmp_path: Path, monkeypatch: pytest.MonkeyPatch):
    data_dir = tmp_path / "data"
    (data_dir / "subdir" / ".hidden.zarr").mkdir(parents=True)
    (data_dir / ".hidden").mkdir()
    (data_dir / "file.nc").write_bytes(b"")
    (data_dir / "notes.txt").write_bytes(b"")
    (data_dir / "subdir" / "RAD_202405280000.zarr" / "reflectivity").mkdir(parents=True)
    (data_dir / "subdir" / "RAD_202405280000.zarr" / ".zmetadata").write_text("{}")
    (data_dir / "subdir" / "UPPER.ZARR").mkdir()
    autowms_dir = tmp_path / "autowms"
    autowms_dir.mkdir()
    (autowms_dir / "upload.h5").write_bytes(b"")
    dataset_dir = tmp_path / "datasets"
    dataset_dir.mkdir()
    (dataset_dir / "my_dataset.xml").write_text("<Configuration/>")

    monkeypatch.setenv("ADAGUC_DATA_DIR", str(data_dir))
    monkeypatch.setenv("ADAGUC_AUTOWMS_DIR", str(autowms_dir))
    monkeypatch.setenv("ADAGUC_DATASET_DIR", str(dataset_dir))
    # The default configuration of the python server
    monkeypatch.delenv("ADAGUC_CONFIG", raising=False)
    monkeypatch.delenv("EXTERNALADDRESS", raising=False)
    yield TestClient(app)


def get_files(client: TestClient, path: str):
    return client.get("/autowms", params={"request": "getfiles", "path": path})


def test_autowms_lists_the_top_level_directories(client: TestClient):
    response = get_files(client, "")
    assert response.status_code == 200
    assert response.headers["content-type"] == "application/json"
    assert response.json() == {
        "result": [
            {"path": "/adaguc::datasets", "name": "adaguc::datasets", "leaf": False},
            {"path": "/adaguc::autowms", "name": "adaguc::autowms", "leaf": False},
            {"path": "/adaguc::data", "name": "adaguc::data", "leaf": False},
        ]
    }


def test_autowms_lists_datasets(client: TestClient):
    assert get_files(client, "/adaguc::datasets").json() == {
        "result": [{"path": "/adaguc::datasets/my_dataset.xml", "adaguc": f"{BASE_URL}adagucserver?dataset=my_dataset&", "name": "my_dataset", "leaf": True}]
    }


def test_autowms_lists_allowed_files_and_directories(client: TestClient):
    assert get_files(client, "/adaguc::data").json() == {
        "result": [
            {"path": "/adaguc::data/subdir", "name": "subdir", "leaf": False},
            {"path": "/adaguc::data/file.nc", "adaguc": f"{BASE_URL}adagucserver?source=file.nc&", "name": "file.nc", "leaf": True},
        ]
    }
    assert get_files(client, "/adaguc::autowms").json() == {
        "result": [{"path": "/adaguc::autowms/upload.h5", "adaguc": f"{BASE_URL}adagucserver?source=upload.h5&", "name": "upload.h5", "leaf": True}]
    }


def test_autowms_lists_zarr_stores_as_files(client: TestClient):
    assert get_files(client, "/adaguc::data/subdir").json() == {
        "result": [
            {
                "path": "/adaguc::data/subdir/RAD_202405280000.zarr",
                "adaguc": f"{BASE_URL}adagucserver?source=subdir%2FRAD_202405280000.zarr&",
                "name": "RAD_202405280000.zarr",
                "leaf": True,
            },
            {
                "path": "/adaguc::data/subdir/UPPER.ZARR",
                "adaguc": f"{BASE_URL}adagucserver?source=subdir%2FUPPER.ZARR&",
                "name": "UPPER.ZARR",
                "leaf": True,
            },
        ]
    }


def test_autowms_uses_the_external_address(client: TestClient, monkeypatch: pytest.MonkeyPatch):
    monkeypatch.setenv("EXTERNALADDRESS", "https://example.com/adaguc")
    assert get_files(client, "/adaguc::datasets").json()["result"][0]["adaguc"] == "https://example.com/adaguc/adagucserver?dataset=my_dataset&"


@pytest.mark.parametrize(
    ("params", "status_code"),
    [
        ({"request": "getfiles", "path": "/adaguc::data/../.."}, 400),
        ({"request": "getfiles", "path": "/adaguc::data/subdir/../../.."}, 400),
        ({"request": "other", "path": ""}, 400),
        ({"request": "getfiles"}, 400),
        ({"path": ""}, 400),
        ({"request": "getfiles", "path": "/adaguc::unknown"}, 404),
        ({"request": "getfiles", "path": "/adaguc::data/does_not_exist"}, 404),
    ],
)
def test_autowms_refuses_wrong_requests(client: TestClient, params: dict, status_code: int):
    response = client.get("/autowms", params=params)
    assert response.status_code == status_code
    assert "result" not in response.json()


@pytest.mark.parametrize("route", ["/wms", "/wcs", "/adagucserver", "/adaguc-server"])
@pytest.mark.parametrize("query", ["service=autowms", "SERVICE=AutoWMS", "%73ervice=%61utowms", "service=WMS&service=autowms", "service=autowms%00x"])
def test_listing_is_only_served_by_the_autowms_route(client: TestClient, route: str, query: str):
    response = client.get(f"{route}?{query}&request=getfiles&path=/adaguc::data")
    assert response.status_code == 400
    assert "file.nc" not in response.text


def test_last_service_parameter_is_the_one_that_counts(client: TestClient):
    # Of a parameter that is given twice only the last one is passed on, here as a WMS request that is not understood
    response = client.get("/wms?service=autowms&service=WMS&request=getfiles&path=/adaguc::data")
    assert response.status_code != 200
    assert "file.nc" not in response.text


def test_errors_do_not_repeat_the_request(client: TestClient):
    response = get_files(client, "/<script>alert(1)</script>")
    assert response.status_code == 404
    assert "script" not in response.text


def test_autowms_lists_the_buckets_of_the_bucket_list(client: TestClient, tmp_path: Path):
    """Each file in the folder buckets of ADAGUC_DATASET_DIR is a bucket, listed as a top level directory with its datasets and its data"""
    (tmp_path / "datasets" / "buckets").mkdir()
    (tmp_path / "datasets" / "buckets" / "mybucket.xml").write_text('<Configuration><S3Bucket location="http://127.0.0.1:9/mybucket"/></Configuration>')
    assert [entry["name"] for entry in get_files(client, "").json()["result"]] == ["adaguc::datasets", "mybucket", "adaguc::autowms", "adaguc::data"]
    assert get_files(client, "/mybucket").json() == {
        "result": [
            {"path": "/mybucket/adaguc::datasets", "name": "adaguc::datasets", "leaf": False},
            {"path": "/mybucket/adaguc::data", "name": "adaguc::data", "leaf": False},
        ]
    }
    # This bucket cannot be reached
    assert get_files(client, "/mybucket/adaguc::data").status_code == 500
