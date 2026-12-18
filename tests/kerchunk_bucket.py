"""
Serves the kerchunk test data over HTTP, like a bucket on S3, for the tests of reading through kerchunk references
(AdagucTests/TestKerchunk.py) and of writing them (AdagucTests/TestKerchunkAnydump.py).
"""

import json
import os
import re
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from xml.sax.saxutils import escape

KERCHUNK_DATA = os.path.join(os.environ["ADAGUC_PATH"], "data/datasets/kerchunk")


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


def serve_bucket():
    """
    For a fixture: starts the server, gives it, and stops it afterwards. The server has url, and requests, which lists what
    was asked.
    """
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
