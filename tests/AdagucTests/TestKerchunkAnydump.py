"""
Tests anydump -kerchunk, which writes the kerchunk reference file of a NetCDF file on disk, over HTTP(S) or on S3.

The reference files that it writes are read back with bin/CCDFDataModel/testkerchunk, which compares every variable with what
the NetCDF library reads from the NetCDF file. More cases are in the unit test itself: CCDFDataModel/testkerchunk.cpp
"""

import json
import os
import subprocess

import pytest

from kerchunk_bucket import serve_bucket

ADAGUC_PATH = os.environ["ADAGUC_PATH"]
NETCDF_DIRECTORY = os.path.join(ADAGUC_PATH, "data/datasets/kerchunk/netcdf")
# The NetCDF4 file has a variable with a checksum (checked), strings, big endian numbers and a variable that was never written
NETCDF4, NETCDF4_VARIABLES = os.path.join(NETCDF_DIRECTORY, "kerchunktest_netcdf4.nc"), 11
NETCDF3, NETCDF3_VARIABLES = os.path.join(NETCDF_DIRECTORY, "kerchunktest_classic.nc"), 8
ANYDUMP = os.path.join(ADAGUC_PATH, "bin/anydump")
COMPARE = os.path.join(ADAGUC_PATH, "bin/CCDFDataModel/testkerchunk")


@pytest.fixture(scope="module", name="bucket")
def bucket_fixture():
    """The kerchunk test data served over HTTP with range requests, like a bucket"""
    yield from serve_bucket()


def anydump(*arguments, env=None) -> subprocess.CompletedProcess:
    """Runs anydump. Without env, it has no credentials for S3 and no endpoint, whatever the environment of the tests has."""
    environment = {key: value for key, value in os.environ.items() if not key.startswith("AWS_")}
    environment.update(env or {})
    return subprocess.run([ANYDUMP, *arguments], capture_output=True, check=False, env=environment)


def read_refs(path) -> dict:
    with open(path, encoding="utf-8") as file:
        references = json.load(file)
    assert references["version"] == 1
    return references["refs"]


def get_locations(refs: dict) -> set:
    """The files that the references point to"""
    return {value[0] for value in refs.values() if isinstance(value, list)}


@pytest.mark.parametrize("netcdf, variables", [(NETCDF4, NETCDF4_VARIABLES), (NETCDF3, NETCDF3_VARIABLES)])
@pytest.mark.parametrize("inline", [0, 300, 20000])
def test_references_read_the_same_as_the_netcdf_file(tmp_path, netcdf, variables, inline):
    reference_file = tmp_path / (os.path.basename(netcdf) + ".kerchunk.json")

    result = anydump("-kerchunk", "-inline", str(inline), "-o", str(reference_file), netcdf)

    assert result.returncode == 0, result.stderr
    # Without a location, the NetCDF file is read from where it is
    assert get_locations(read_refs(reference_file)) <= {netcdf}
    if not os.path.isfile(COMPARE):
        pytest.skip(f"{COMPARE} is not built")
    compared = subprocess.run([COMPARE, netcdf, str(reference_file)], capture_output=True, text=True, check=False)
    output = compared.stdout + compared.stderr
    assert compared.returncode == 0, output
    assert f"is the same as the NetCDF file ({variables} variables)" in output, output


def test_references_point_to_the_location(tmp_path):
    location = "https://example.test/bucket/a%20file.nc"
    reference_file = tmp_path / "references.kerchunk.json"

    assert anydump("-kerchunk", "-location", location, "-inline", "0", "-o", str(reference_file), NETCDF4).returncode == 0

    refs = read_refs(reference_file)
    assert get_locations(refs) == {location}
    assert refs["lat/0"][1:] == [2089, 152]
    # Strings cannot be pointed to: they are in the reference file, whatever the threshold
    assert refs["station_name/0"].startswith("base64:")
    # The filters are in the order of the NetCDF file, which has the checksum first
    assert json.loads(refs["checked/.zarray"])["filters"] == [
        {"id": "fletcher32"},
        {"id": "shuffle", "elementsize": 4},
        {"id": "zlib", "level": 6},
    ]
    # The _FillValue is the fill value of the array, like kerchunk writes it
    assert json.loads(refs["temperature/.zarray"])["fill_value"] == -9999.0
    assert "_FillValue" not in json.loads(refs["temperature/.zattrs"])


def test_small_variables_are_in_the_reference_file(tmp_path):
    reference_file = tmp_path / "references.kerchunk.json"

    assert anydump("-kerchunk", "-inline", "1000", "-o", str(reference_file), NETCDF4).returncode == 0

    refs = read_refs(reference_file)
    # lat is 152 bytes; the chunks of temperature are about 300 bytes each, but together they are more than the threshold
    assert refs["lat/0"].startswith("base64:")
    assert all(isinstance(value, list) for key, value in refs.items() if key.startswith("temperature/") and "/." not in key)


def test_references_go_to_the_standard_output_without_an_output_file(tmp_path):
    reference_file = tmp_path / "references.kerchunk.json"
    assert anydump("-kerchunk", "-o", str(reference_file), NETCDF3).returncode == 0

    result = anydump("-kerchunk", NETCDF3)

    assert result.returncode == 0
    assert result.stdout == reference_file.read_bytes()


def test_a_file_that_is_not_netcdf_fails_and_leaves_nothing_behind(tmp_path):
    not_netcdf = tmp_path / "not_netcdf.nc"
    not_netcdf.write_text("This is not a NetCDF file")
    reference_file = tmp_path / "references.kerchunk.json"

    result = anydump("-kerchunk", "-o", str(reference_file), str(not_netcdf))

    assert result.returncode == 1
    assert b"as a NetCDF file" in result.stderr
    assert os.listdir(tmp_path) == ["not_netcdf.nc"]


def test_anydump_shows_a_reference_file_as_adaguc_reads_it(tmp_path):
    reference_file = tmp_path / "references.kerchunk.json"
    assert anydump("-kerchunk", "-o", str(reference_file), NETCDF4).returncode == 0

    result = anydump("-h", str(reference_file))

    assert result.returncode == 0
    header = result.stdout.decode()
    assert "float temperature(time, lat, lon) ;" in header
    assert 'temperature:standard_name = "air_temperature" ;' in header


@pytest.mark.parametrize("netcdf", [NETCDF4, NETCDF3])
def test_a_file_over_http_gives_the_same_references_as_the_file_on_disk(tmp_path, bucket, netcdf):
    name = os.path.basename(netcdf)
    location = f"s3://knmi/{name}"
    assert anydump("-kerchunk", "-location", location, "-o", str(tmp_path / "disk.json"), netcdf).returncode == 0
    bucket.supports_ranges = True
    bucket.requests.clear()

    result = anydump("-kerchunk", "-location", location, "-o", str(tmp_path / "http.json"), f"{bucket.url}/bucket/netcdf/{name}")

    assert result.returncode == 0, result.stderr
    assert (tmp_path / "http.json").read_bytes() == (tmp_path / "disk.json").read_bytes()
    # The file is read with range requests: one for its headers, and some for the small variables that go in the references
    assert 1 <= len(bucket.requests) <= 4, bucket.requests
    assert all(path == f"/bucket/netcdf/{name}" and byte_range is not None for path, byte_range, _, _ in bucket.requests)
    assert bucket.requests[0][1] == "bytes=0-131071"
    # Not on S3: not signed
    assert all(authorization is None for _, _, authorization, _ in bucket.requests)


def test_references_of_a_file_over_http_point_to_its_url(tmp_path, bucket):
    url = f"{bucket.url}/bucket/netcdf/kerchunktest_netcdf4.nc"
    reference_file = tmp_path / "references.kerchunk.json"

    assert anydump("-kerchunk", "-inline", "0", "-o", str(reference_file), url).returncode == 0

    assert get_locations(read_refs(reference_file)) == {url}
    # The references read the file from where they point to, with adaguc-server
    result = anydump("-v", "lat", str(reference_file))
    assert result.returncode == 0 and b"[50.6, 50.8, 51, " in result.stdout, result.stderr


def test_a_file_on_s3_is_read_with_signed_requests(tmp_path, bucket):
    env = {"AWS_ACCESS_KEY_ID": "testkey", "AWS_SECRET_ACCESS_KEY": "testsecret", "AWS_REGION": "eu-test-1"}
    assert (
        anydump(
            "-kerchunk", "-location", "s3://bucket/netcdf/kerchunktest_netcdf4.nc", "-o", str(tmp_path / "disk.json"), NETCDF4
        ).returncode
        == 0
    )

    def is_signed(request):
        return (
            request[2] is not None
            and request[2].startswith("AWS4-HMAC-SHA256 Credential=testkey/")
            and "/eu-test-1/s3/aws4_request" in request[2]
        )

    # As an object at an endpoint: mode s3 says that it is on S3
    bucket.requests.clear()
    by_url = tmp_path / "by_url.json"
    result = anydump("-kerchunk", "-inline", "0", "-o", str(by_url), f"{bucket.url}/bucket/netcdf/kerchunktest_netcdf4.nc#mode=s3", env=env)
    assert result.returncode == 0, result.stderr
    assert len(bucket.requests) >= 1 and all(is_signed(request) for request in bucket.requests), bucket.requests
    # Without what says how to read it
    assert get_locations(read_refs(by_url)) == {f"{bucket.url}/bucket/netcdf/kerchunktest_netcdf4.nc"}

    # As s3://<bucket>/<key>, at the endpoint in the environment
    bucket.requests.clear()
    by_s3 = tmp_path / "by_s3.json"
    result = anydump(
        "-kerchunk", "-o", str(by_s3), "s3://bucket/netcdf/kerchunktest_netcdf4.nc", env={**env, "AWS_ENDPOINT_URL": bucket.url}
    )
    assert result.returncode == 0, result.stderr
    assert len(bucket.requests) >= 1 and all(is_signed(request) for request in bucket.requests), bucket.requests
    assert all(request[0] == "/bucket/netcdf/kerchunktest_netcdf4.nc" for request in bucket.requests)
    # The references point to where the file was read from
    assert by_s3.read_bytes() == (tmp_path / "disk.json").read_bytes()
    # On the standard output there is nothing but the references: what is logged about the credentials is not in between
    result = anydump("-kerchunk", "s3://bucket/netcdf/kerchunktest_netcdf4.nc", env={**env, "AWS_ENDPOINT_URL": bucket.url})
    assert result.returncode == 0 and result.stdout == by_s3.read_bytes()
    assert b"Found S3 credentials via [env]" in result.stderr

    # Without credentials the requests are not signed
    bucket.requests.clear()
    assert anydump("-kerchunk", "-o", str(by_url), f"{bucket.url}/bucket/netcdf/kerchunktest_netcdf4.nc#mode=s3").returncode == 0
    assert len(bucket.requests) >= 1 and all(request[2] is None for request in bucket.requests)


def test_a_file_over_http_that_is_not_there_fails_and_leaves_nothing_behind(tmp_path, bucket):
    reference_file = tmp_path / "references.kerchunk.json"

    result = anydump("-kerchunk", "-o", str(reference_file), f"{bucket.url}/bucket/netcdf/not_there.nc")

    assert result.returncode == 1
    assert b"unable to read [" in result.stderr and b"it does not exist (HTTP status 404)" in result.stderr
    assert os.listdir(tmp_path) == []


def test_a_small_file_is_read_from_a_server_without_range_requests(tmp_path, bucket):
    """The server sends the whole file for every request. That is taken for a file that is as small as what is read first."""
    assert anydump("-kerchunk", "-location", "file.nc", "-o", str(tmp_path / "disk.json"), NETCDF4).returncode == 0
    bucket.supports_ranges = False
    try:
        result = anydump(
            "-kerchunk", "-location", "file.nc", "-o", str(tmp_path / "http.json"), f"{bucket.url}/bucket/netcdf/kerchunktest_netcdf4.nc"
        )
    finally:
        bucket.supports_ranges = True

    assert result.returncode == 0, result.stderr
    assert (tmp_path / "http.json").read_bytes() == (tmp_path / "disk.json").read_bytes()
