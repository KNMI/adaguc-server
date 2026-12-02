"""
Tests EDR for the datasets of a bucket: /<name of the bucket>/edr/ has the datasets <bucket>/<name> as collections, like
/edr/ has the datasets that are not in a bucket. The "bucket" here is a Dataset in a folder on disk, which is what a S3Bucket
stands for (see doc/configuration/S3Bucket.md); the datasets of a bucket on S3 are tested in tests/AdagucTests/TestAutoWMS.py.
"""

import os
from pathlib import Path
from urllib.parse import urlsplit

import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from fastapi.testclient import TestClient

from main import app

BUCKET = "mybucket"
COLLECTION = "adaguc.tests.members.mycollection"
POSITION = f"collections/{COLLECTION}/instances/202503010000/position?coords=POINT(4.76389 52.308601)"


@pytest.fixture(name="client")
def fixture_client(tmp_path: Path, monkeypatch: pytest.MonkeyPatch):
    """The configuration of the EDR tests, with the same datasets also in the folder of a bucket, of which one is scanned"""
    adaguc_path = os.environ["ADAGUC_PATH"]
    config = (Path(adaguc_path) / "data" / "config" / "adaguc.dataset.xml").read_text()
    in_bucket = f'<Dataset name="{BUCKET}/adaguc::datasets" enabled="true" location="{{ADAGUC_DATASET_DIR}}/"/>'
    config_file = tmp_path / "adaguc.dataset.bucket.xml"
    config_file.write_text(config.replace("<!-- End of configuration /-->", in_bucket))
    assert in_bucket in config_file.read_text()
    monkeypatch.setenv("ADAGUC_CONFIG", str(config_file))
    monkeypatch.delenv("EXTERNALADDRESS", raising=False)
    for dataset in (f"{BUCKET}/adaguc.tests.members.xml", "adaguc.tests.members.xml"):
        status, data, _ = AdagucTestTools().runADAGUCServer(args=["--updatedb", "--config", f"{config_file},{dataset}"], isCGI=False, showLogOnError=False)
        assert status == 0, data
    yield TestClient(app)


def test_bucket_edr_lists_the_datasets_of_the_bucket_as_collections(client: TestClient):
    response = client.get(f"/{BUCKET}/edr/collections")
    assert response.status_code == 200
    collections = response.json()
    # Only the dataset that is scanned as a dataset of the bucket, named without the bucket
    assert [collection["id"] for collection in collections["collections"]] == [COLLECTION]
    # All links stay in the bucket, and resolve
    hrefs = [link["href"] for link in collections["links"]] + [link["href"] for link in collections["collections"][0]["links"]]
    assert hrefs and all(urlsplit(href).path.startswith(f"/{BUCKET}/edr/collections") for href in hrefs)
    position_link = collections["collections"][0]["data_queries"]["position"]["link"]["href"]
    assert urlsplit(position_link).path == f"/{BUCKET}/edr/collections/{COLLECTION}/position"
    for href in hrefs:
        if urlsplit(href).path.rsplit("/", 1)[-1] not in ("position", "cube", "trajectory", "locations"):
            assert client.get(urlsplit(href).path).status_code == 200, href


def test_bucket_edr_landing_page_links_stay_in_the_bucket(client: TestClient):
    response = client.get(f"/{BUCKET}/edr/")
    assert response.status_code == 200
    hrefs = {link["rel"]: urlsplit(link["href"]).path for link in response.json()["links"]}
    assert hrefs["self"] == f"/{BUCKET}/edr/"
    assert hrefs["data"] == f"/{BUCKET}/edr/collections"
    for href in hrefs.values():
        assert client.get(href).status_code == 200, href


def test_bucket_edr_position_gives_the_data_of_the_dataset_in_the_bucket(client: TestClient):
    in_bucket = client.get(f"/{BUCKET}/edr/{POSITION}")
    assert in_bucket.status_code == 200
    assert in_bucket.json()["ranges"]["mymemberdata"]["values"] == [152055950.0]
    assert in_bucket.json() == client.get(f"/edr/{POSITION}").json()

    collection = client.get(f"/{BUCKET}/edr/collections/{COLLECTION}")
    assert collection.status_code == 200
    assert collection.json()["id"] == COLLECTION
    instances = client.get(f"/{BUCKET}/edr/collections/{COLLECTION}/instances")
    assert instances.status_code == 200
    assert all(urlsplit(link["href"]).path.startswith(f"/{BUCKET}/edr/") for instance in instances.json()["instances"] for link in instance["links"])


def test_edr_without_bucket_does_not_list_the_datasets_of_buckets(client: TestClient):
    collection_ids = [collection["id"] for collection in client.get("/edr/collections").json()["collections"]]
    assert COLLECTION in collection_ids
    assert not any("/" in collection_id or BUCKET in collection_id for collection_id in collection_ids)
    hrefs = [link["href"] for collection in client.get("/edr/collections").json()["collections"] for link in collection["links"]]
    assert all(urlsplit(href).path.startswith("/edr/collections") for href in hrefs)


@pytest.mark.parametrize(
    ("url", "status_code"),
    [
        ("/otherbucket/edr/collections/adaguc.tests.members.mycollection", 404),
        (f"/{BUCKET}/edr/collections/does_not_exist", 404),
        # A dataset that is on disk, but not scanned as a dataset of the bucket
        (f"/{BUCKET}/edr/collections/netcdf_5d.data_5d", 404),
        ("/bad%3Bname/edr/collections", 404),
    ],
)
def test_bucket_edr_unknown_bucket_or_collection(client: TestClient, url: str, status_code: int):
    assert client.get(url).status_code == status_code


def test_bucket_edr_of_a_bucket_without_datasets_has_no_collections(client: TestClient):
    response = client.get("/otherbucket/edr/collections")
    assert response.status_code == 200
    assert response.json()["collections"] == []
