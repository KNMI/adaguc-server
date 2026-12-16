"""
Tests the reader of kerchunk references: NetCDF3 and NetCDF4 files read through reference files, without the NetCDF library.

Every test compares what a layer gives through references with what the layer of the same NetCDF files gives with the NetCDF
library. The test data is written by data/datasets/kerchunk/create_kerchunk_test_data.py
"""

import json
import os
import re
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from xml.sax.saxutils import escape

import pytest
from adaguc.AdagucTestTools import AdagucTestTools

from conftest import make_adaguc_env, update_db

ADAGUC_PATH = os.environ["ADAGUC_PATH"]
KERCHUNK_DATA = os.path.join(ADAGUC_PATH, "data/datasets/kerchunk")

TIMES = ["2024-06-01T00:00:00Z", "2024-06-01T06:00:00Z", "2024-06-01T12:00:00Z", "2024-06-01T18:00:00Z", "2024-06-02T00:00:00Z"]
# The times in kerchunktest_netcdf4.nc, the file of the layer over HTTP
TIMES_NETCDF4 = TIMES[2:]

GETMAP = (
    "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&WIDTH=200&HEIGHT=160&CRS=EPSG%3A4326&BBOX=50,2,55,9&STYLES=&FORMAT=image/png&TRANSPARENT=TRUE"
)


def to_bytes(data):
    return data.getvalue() if hasattr(data, "getvalue") else data


def run(env, query):
    status, data, _ = AdagucTestTools().runADAGUCServer(query, env=env)
    assert status == 0, query
    return to_bytes(data)


def get_time_extent(capabilities: str, layer: str) -> str:
    """The values of the time dimension of a layer in a WMS 1.3.0 GetCapabilities document"""
    found = re.search(
        r"<Name>" + re.escape(layer) + r"</Name>.*?<Dimension name=\"time\"[^>]*>([^<]*)</Dimension>", capabilities, re.DOTALL
    )
    assert found, f"layer {layer} has no time dimension"
    return found.group(1).strip()


class BucketHandler(BaseHTTPRequestHandler):
    """
    Serves the kerchunk test data as http://host:port/bucket/..., with range requests, and lists it like the ListObjectsV2 of S3.
    Every request is kept in the server, so that the tests can tell what was read: path, Range, Authorization and
    X-Amz-Security-Token. http://host:port/credentials is a container credentials endpoint, like the one of ECS.
    """

    def log_message(self, *_):
        pass

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        query = urllib.parse.parse_qs(url.query)
        self.server.requests.append(
            (
                urllib.parse.unquote(url.path),
                self.headers.get("Range"),
                self.headers.get("Authorization"),
                self.headers.get("X-Amz-Security-Token"),
            )
        )
        if url.path == "/credentials":
            self.credentials()
            return
        if url.path == "/bucket" and query.get("list-type") == ["2"]:
            self.list_objects(query.get("prefix", [""])[0])
            return
        path = os.path.normpath(os.path.join(KERCHUNK_DATA, urllib.parse.unquote(url.path).removeprefix("/bucket/")))
        is_gone = self.server.gone_suffix is not None and path.endswith(self.server.gone_suffix)
        if not url.path.startswith("/bucket/") or not path.startswith(KERCHUNK_DATA) or not os.path.isfile(path) or is_gone:
            self.send_error(404)
            return
        with open(path, "rb") as file:
            content = file.read()
        status = 200
        byte_range = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range") or "")
        headers = {}
        if byte_range and self.server.supports_ranges:
            first = int(byte_range.group(1))
            last = min(int(byte_range.group(2)), len(content) - 1) if byte_range.group(2) else len(content) - 1
            if first >= len(content):
                self.send_error(416)
                return
            headers["Content-Range"] = f"bytes {first}-{last}/{len(content)}"
            content = content[first : last + 1]
            status = 206
        self.send_response(status)
        self.send_header("Content-Length", str(len(content)))
        for name, value in headers.items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(content)

    def credentials(self):
        """Temporary credentials, as the container credentials endpoint gives them to a task with a role"""
        if self.headers.get("Authorization") != self.server.credentials_token:
            self.send_error(401)
            return
        body = json.dumps(
            {
                "RoleArn": "arn:aws:iam::123456789012:role/test",
                "AccessKeyId": "ASIATESTKEY",
                "SecretAccessKey": "testsecret",
                "Token": "testsessiontoken",
                "Expiration": "2099-01-01T00:00:00Z",
            }
        ).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def list_objects(self, prefix):
        keys = []
        for directory, _, names in os.walk(KERCHUNK_DATA):
            for name in names:
                key = os.path.relpath(os.path.join(directory, name), KERCHUNK_DATA)
                if key.startswith(prefix):
                    keys.append(key)
        contents = "".join(
            f"<Contents><Key>{escape(key)}</Key><LastModified>{self.server.last_modified}</LastModified><Size>1</Size></Contents>"
            for key in sorted(keys)
        )
        body = (
            '<?xml version="1.0" encoding="UTF-8"?><ListBucketResult xmlns="http://s3.amazonaws.com/doc/2006-03-01/">'
            f"<Name>bucket</Name><Prefix>{escape(prefix)}</Prefix><IsTruncated>false</IsTruncated>{contents}</ListBucketResult>"
        ).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/xml")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


@pytest.fixture(scope="module")
def bucket():
    """The kerchunk test data served over HTTP; gives the server, of which requests lists what was asked"""
    server = ThreadingHTTPServer(("127.0.0.1", 0), BucketHandler)
    server.requests = []
    server.supports_ranges = True
    # Files with a name ending in this are answered with 404, as if they were removed
    server.gone_suffix = None
    server.last_modified = "2024-06-03T10:11:12.000Z"
    server.credentials_token = "testauthorizationtoken"
    server.url = f"http://127.0.0.1:{server.server_address[1]}"
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    yield server
    server.shutdown()
    server.server_close()


class TestKerchunk:
    testresultspath = "testresults/TestKerchunk/"

    AdagucTestTools().mkdir_p(testresultspath)

    @staticmethod
    def env():
        env = make_adaguc_env("{ADAGUC_PATH}/data/config/datasets/adaguc.tests.kerchunk.xml")
        update_db(env)
        return env

    @staticmethod
    def http_env(bucket):
        env = make_adaguc_env("{ADAGUC_PATH}/data/config/datasets/adaguc.tests.kerchunk_http.xml")
        env["ADAGUCENV_KERCHUNK_TEST_URL"] = bucket.url
        # Not signed: the test server is a public bucket
        env["AWS_ACCESS_KEY_ID"] = ""
        env["AWS_SECRET_ACCESS_KEY"] = ""
        return env

    def test_kerchunk_layers_have_the_times_of_the_netcdf_layer(self):
        capabilities = run(self.env(), "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities").decode()
        expected = get_time_extent(capabilities, "temperature_netcdf")
        assert expected == "2024-06-01T00:00:00Z/2024-06-02T00:00:00Z/PT6H"
        for layer in ["temperature_kerchunk", "temperature_virtualizarr", "counts_netcdf", "counts_kerchunk", "counts_virtualizarr"]:
            assert get_time_extent(capabilities, layer) == expected, layer

    @pytest.mark.parametrize("variable", ["temperature", "counts"])
    @pytest.mark.parametrize("time", TIMES)
    def test_kerchunk_getmap_is_the_same_as_netcdf(self, variable: str, time: str):
        env = self.env()
        images = {}
        for source in ["netcdf", "kerchunk", "virtualizarr"]:
            images[source] = run(env, f"{GETMAP}&LAYERS={variable}_{source}&TIME={time}")
            AdagucTestTools().writetofile(f"{self.testresultspath}getmap_{variable}_{source}_{time}.png".replace(":", "_"), images[source])
        assert images["netcdf"][:4] == b"\x89PNG"
        assert images["kerchunk"] == images["netcdf"]
        assert images["virtualizarr"] == images["netcdf"]

    def test_kerchunk_getmap_shows_data(self):
        """Guards the comparison above: the time steps differ, so the images are not all empty or all the same"""
        env = self.env()
        images = {run(env, f"{GETMAP}&LAYERS=temperature_kerchunk&TIME={time}") for time in TIMES}
        assert len(images) == len(TIMES)

    @pytest.mark.parametrize("variable", ["temperature", "counts"])
    def test_kerchunk_getfeatureinfo_timeseries_is_the_same_as_netcdf(self, variable: str):
        env = self.env()
        results = {}
        for source in ["netcdf", "kerchunk", "virtualizarr"]:
            layer = f"{variable}_{source}"
            data = run(
                env,
                f"SERVICE=WMS&VERSION=1.3.0&REQUEST=GetFeatureInfo&LAYERS={layer}&QUERY_LAYERS={layer}&CRS=EPSG%3A4326&BBOX=50,2,55,9&WIDTH=200&HEIGHT=160"
                f"&I=100&J=80&INFO_FORMAT=application/json&STYLES=&TIME={TIMES[0]}/{TIMES[-1]}",
            )
            results[source] = json.loads(data.decode().replace(layer, variable))
        values = results["netcdf"][0]["data"]
        assert len(values) == len(TIMES)
        if variable == "temperature":
            # The chunks of the fourth time step were never written in the NetCDF4 file: there is no data
            assert values[TIMES[3]] == "nodata"
            assert 270 < float(values[TIMES[4]]) < 300
        assert results["kerchunk"] == results["netcdf"]
        assert results["virtualizarr"] == results["netcdf"]

    def test_kerchunk_wcs_getcoverage_is_the_same_as_netcdf(self):
        env = self.env()
        results = {}
        for source in ["netcdf", "kerchunk"]:
            results[source] = run(
                env,
                f"SERVICE=WCS&REQUEST=GetCoverage&COVERAGE=temperature_{source}&CRS=EPSG%3A4326&FORMAT=aaigrid&BBOX=3,50.6,7.8,54.2&RESX=0.2&RESY=0.2&TIME={TIMES[1]}",
            )
        assert len(results["netcdf"]) > 1000
        assert results["kerchunk"] == results["netcdf"]

    def test_kerchunk_scan_one_reference_file(self):
        """A reference file given with path is scanned for the layers of its directory"""
        env = make_adaguc_env("{ADAGUC_PATH}/data/config/datasets/adaguc.tests.kerchunk.xml")
        update_db(env, filepath=f"{KERCHUNK_DATA}/references_kerchunk/kerchunktest_classic.nc.kerchunk.json", force_update=True)
        update_db(env, force_update=True)
        capabilities = run(env, "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities").decode()
        assert get_time_extent(capabilities, "temperature_kerchunk") == "2024-06-01T00:00:00Z/2024-06-02T00:00:00Z/PT6H"

    def test_kerchunk_over_http_reads_ranges(self, bucket):
        env = self.http_env(bucket)
        bucket.supports_ranges = True
        update_db(env, force_update=True)
        capabilities = run(env, "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities").decode()
        assert get_time_extent(capabilities, "temperature_http") == f"{TIMES_NETCDF4[0]}/{TIMES_NETCDF4[-1]}/PT6H"

        netcdf_env = self.env()
        for time in TIMES_NETCDF4:
            bucket.requests.clear()
            image = run(env, f"{GETMAP}&LAYERS=temperature_http&TIME={time}")
            assert image == run(netcdf_env, f"{GETMAP}&LAYERS=temperature_netcdf&TIME={time}"), time
            reference_requests = [request for request in bucket.requests if request[0].endswith(".kerchunk.json")]
            netcdf_requests = [request for request in bucket.requests if request[0].endswith(".nc")]
            # The reference file is read whole and once; of the NetCDF file only parts are read
            assert [request[1] for request in reference_requests] == [None]
            assert all(request[0] == "/bucket/netcdf/kerchunktest_netcdf4.nc" and request[1] is not None for request in netcdf_requests)
            assert len(bucket.requests) == len(reference_requests) + len(netcdf_requests)
            # The coordinates (lat, lon and time) are read together, with one request
            coordinates = 1
            if time == TIMES_NETCDF4[1]:
                # The chunks of this time step were never written: there is no data to read
                assert len(netcdf_requests) == coordinates
            else:
                # The four chunks of a time step lie in two places in the file, and chunks next to each other are read together
                assert coordinates + 1 <= len(netcdf_requests) <= coordinates + 4
                size = os.path.getsize(f"{KERCHUNK_DATA}/netcdf/kerchunktest_netcdf4.nc")
                read = sum(
                    int(last) - int(first) + 1
                    for first, last in (request[1].removeprefix("bytes=").split("-") for request in netcdf_requests)
                )
                # Ranges that lie close to each other are read with one request, and in a file this small most do
                assert read < size

    def test_kerchunk_chunks_are_fetched_once(self, bucket):
        """
        A chunk that was read is kept in memory for the rest of the request. The two layers read the same NetCDF file through
        two locations of the same reference file, so the second gets the data from the cache: only its coordinates are
        fetched again.
        """
        env = self.http_env(bucket)
        bucket.supports_ranges = True
        update_db(env, force_update=True)
        time = TIMES_NETCDF4[0]

        def netcdf_requests(layers):
            bucket.requests.clear()
            run(env, f"{GETMAP}&LAYERS={layers}&TIME={time}")
            return [request for request in bucket.requests if request[0].endswith(".nc")]

        one_layer = netcdf_requests("temperature_http")
        two_layers = netcdf_requests("temperature_http,temperature_s3")
        coordinates = 1
        assert len(one_layer) > coordinates
        assert len(two_layers) == len(one_layer) + coordinates

    def test_kerchunk_over_http_without_range_support(self, bucket):
        """A server that answers a range request with the whole file still gives the right image"""
        env = self.http_env(bucket)
        bucket.supports_ranges = True
        update_db(env, force_update=True)
        bucket.supports_ranges = False
        try:
            image = run(env, f"{GETMAP}&LAYERS=temperature_http&TIME={TIMES_NETCDF4[0]}")
        finally:
            bucket.supports_ranges = True
        assert image == run(self.env(), f"{GETMAP}&LAYERS=temperature_netcdf&TIME={TIMES_NETCDF4[0]}")

    def test_kerchunk_file_that_is_gone_gives_an_error(self, bucket):
        """
        When the NetCDF file cannot be read, the request fails with an error. The error does not tell where the NetCDF file
        is: that is in the log.
        """
        env = self.http_env(bucket)
        bucket.supports_ranges = True
        update_db(env, force_update=True)
        bucket.gone_suffix = ".nc"
        try:
            status, data, _ = AdagucTestTools().runADAGUCServer(f"{GETMAP}&LAYERS=temperature_http&TIME={TIMES_NETCDF4[0]}", env=env)
        finally:
            bucket.gone_suffix = None
        message = to_bytes(data).decode(errors="replace")
        # Not a crash: the answer is a service exception
        assert status == 0
        assert "ServiceException" in message
        assert "HTTP status 404" in message
        # The file of the layer is named, like for every layer that cannot be read; the NetCDF file it points to is not
        assert "/bucket/netcdf/" not in message

    def test_kerchunk_is_not_an_automatic_resource(self):
        """
        A reference file says where its data is read from, also outside the directories of automatic resources and over the
        network. So it is refused as source=, where the NetCDF file next to it is accepted.
        """
        env = {"ADAGUC_CONFIG": ADAGUC_PATH + "/data/config/adaguc.autoresource.xml"}
        query = "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities&source="
        status, data, _ = AdagucTestTools().runADAGUCServer(query + "kerchunk/netcdf/kerchunktest_netcdf4.nc", env=env)
        assert status == 0
        assert "<Name>temperature</Name>" in to_bytes(data).decode()
        _, data, _ = AdagucTestTools().runADAGUCServer(query + "kerchunk/references_kerchunk/kerchunktest_netcdf4.nc.kerchunk.json", env=env)
        message = to_bytes(data).decode(errors="replace")
        assert "ServiceException" in message
        assert "Kerchunk reference files are not supported as automatic resource" in message
        assert "<Name>temperature</Name>" not in message

    def test_kerchunk_scan_s3_directory(self, bucket):
        """The reference files below a prefix of a bucket are listed and scanned like the files of a directory"""
        env = self.http_env(bucket)
        bucket.requests.clear()
        update_db(env, force_update=True)
        listings = [request for request in bucket.requests if request[0] == "/bucket"]
        assert len(listings) >= 1
        # Without credentials nothing is signed
        assert all(request[2] is None for request in bucket.requests)

        capabilities = run(env, "SERVICE=WMS&VERSION=1.3.0&REQUEST=GetCapabilities").decode()
        assert get_time_extent(capabilities, "temperature_s3") == f"{TIMES[0]}/{TIMES[-1]}/PT6H"
        netcdf_env = self.env()
        for time in TIMES:
            image = run(env, f"{GETMAP}&LAYERS=temperature_s3&TIME={time}")
            assert image == run(netcdf_env, f"{GETMAP}&LAYERS=temperature_netcdf&TIME={time}"), time

        # An object given with path is scanned when it is in the directory of the layer
        update_db(
            env,
            filepath=f"{bucket.url}/bucket/references_kerchunk/kerchunktest_classic.nc.kerchunk.json#mode=kerchunk,s3",
            force_update=True,
        )

    def test_kerchunk_s3_objects_are_scanned_again_when_they_are_written_again(self, bucket):
        env = self.http_env(bucket)
        # The second of the two reference files in the directory: a scan always opens the first one, to learn the dimensions
        reference_file = "/bucket/references_kerchunk/kerchunktest_netcdf4.nc.kerchunk.json"

        def scan():
            bucket.requests.clear()
            update_db(env, force_update=True)
            assert any(request[0] == "/bucket" for request in bucket.requests)
            return len([request for request in bucket.requests if request[0] == reference_file])

        scan()
        # Nothing changed in the bucket: the reference file is only read for the layer that has it as its single file
        assert scan() == 1
        bucket.last_modified = "2024-06-04T10:11:12.000Z"
        try:
            # The listing gives a new modification date: it is also read for the layer of the directory
            assert scan() == 2
        finally:
            bucket.last_modified = "2024-06-03T10:11:12.000Z"
            scan()

    def test_kerchunk_requests_to_s3_are_signed_with_credentials(self, bucket):
        env = self.http_env(bucket)
        env["AWS_ACCESS_KEY_ID"] = "testkey"
        env["AWS_SECRET_ACCESS_KEY"] = "testsecret"
        env["AWS_REGION"] = "eu-test-1"
        bucket.requests.clear()
        update_db(env, force_update=True)
        s3_requests = [request for request in bucket.requests if request[0] == "/bucket" or "kerchunktest_classic" in request[0]]
        assert len(s3_requests) >= 2
        for request in s3_requests:
            assert (
                request[2] is not None
                and request[2].startswith("AWS4-HMAC-SHA256 Credential=testkey/")
                and "/eu-test-1/s3/aws4_request" in request[2]
            ), request
        # The layer that is not on S3 (mode kerchunk without s3) is read without signature, also with credentials in the environment
        bucket.requests.clear()
        run(env, f"{GETMAP}&LAYERS=temperature_http&TIME={TIMES_NETCDF4[0]}")
        assert len(bucket.requests) >= 2
        assert all(request[2] is None for request in bucket.requests)

    def test_kerchunk_requests_to_s3_are_signed_with_container_credentials(self, bucket):
        """Without credentials in the environment, the credentials of the container credentials endpoint are used, as on ECS"""
        env = self.http_env(bucket)
        del env["AWS_ACCESS_KEY_ID"]
        del env["AWS_SECRET_ACCESS_KEY"]
        # On ECS this is AWS_CONTAINER_CREDENTIALS_RELATIVE_URI on 169.254.170.2; the full URI takes the test server
        env["AWS_CONTAINER_CREDENTIALS_FULL_URI"] = f"{bucket.url}/credentials"
        env["AWS_CONTAINER_AUTHORIZATION_TOKEN"] = bucket.credentials_token
        env["AWS_REGION"] = "eu-test-1"
        bucket.requests.clear()
        update_db(env, force_update=True)
        credentials_requests = [request for request in bucket.requests if request[0] == "/credentials"]
        assert len(credentials_requests) >= 1
        # The authorization token is sent to the endpoint
        assert all(request[2] == bucket.credentials_token for request in credentials_requests)
        s3_requests = [request for request in bucket.requests if request[0] == "/bucket" or "kerchunktest_classic" in request[0]]
        assert len(s3_requests) >= 2
        # The credentials are fetched once per process, not for every request
        assert len(credentials_requests) < len(s3_requests)
        for request in s3_requests:
            assert (
                request[2] is not None
                and request[2].startswith("AWS4-HMAC-SHA256 Credential=ASIATESTKEY/")
                and "/eu-test-1/s3/aws4_request" in request[2]
                and "x-amz-security-token" in request[2]
            ), request
            assert request[3] == "testsessiontoken", request

    def test_kerchunk_without_container_credentials_is_not_signed(self, bucket):
        """When the endpoint refuses, the requests are not signed: a public bucket can still be read"""
        env = self.http_env(bucket)
        del env["AWS_ACCESS_KEY_ID"]
        del env["AWS_SECRET_ACCESS_KEY"]
        env["AWS_CONTAINER_CREDENTIALS_FULL_URI"] = f"{bucket.url}/credentials"
        env["AWS_CONTAINER_AUTHORIZATION_TOKEN"] = "wrongtoken"
        bucket.requests.clear()
        update_db(env, force_update=True)
        assert any(request[0] == "/credentials" for request in bucket.requests)
        s3_requests = [request for request in bucket.requests if request[0] == "/bucket" or "kerchunktest_classic" in request[0]]
        assert len(s3_requests) >= 2
        assert all(request[2] is None for request in s3_requests)
