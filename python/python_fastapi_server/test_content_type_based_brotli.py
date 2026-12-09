import pytest
from starlette.datastructures import Headers

from routers.ContentTypeBasedBrotli import get_accepted_encodings


@pytest.mark.parametrize(
    "accept_encoding, expected",
    [
        ("", set()),
        ("gzip, deflate, br, zstd", {"gzip", "deflate", "br", "zstd"}),
        ("br;q=1.0, gzip;q=0.8, *;q=0.1", {"br", "gzip", "*"}),
        ("GZIP", {"gzip"}),
        ("gzip;q=0, br", {"br"}),
        ("gzip; q=0.000", set()),
        # Not a substring match: "brotli" or "x-gzip" are no br or gzip
        ("brotli, x-gzip", {"brotli", "x-gzip"}),
    ],
)
def test_get_accepted_encodings(accept_encoding: str, expected: set[str]):
    assert get_accepted_encodings(Headers({"Accept-Encoding": accept_encoding})) == expected


def test_get_accepted_encodings_without_header():
    assert get_accepted_encodings(Headers({})) == set()


def make_app(body: bytes, media_type: str, chunks: int = 1):
    """A FastAPI app with one route that returns body with media_type, streamed in chunks if chunks > 1"""
    from fastapi import FastAPI
    from fastapi.responses import Response, StreamingResponse
    from routers.ContentTypeBasedBrotli import ContentTypeBasedBrotli

    app = FastAPI()

    @app.get("/data")
    async def data():
        if chunks == 1:
            return Response(content=body, media_type=media_type)
        size = len(body) // chunks + 1

        async def parts():
            for i in range(0, len(body), size):
                yield body[i : i + size]

        return StreamingResponse(parts(), media_type=media_type)

    app.add_middleware(ContentTypeBasedBrotli)
    return app


def get_raw(app, accept_encoding: str):
    """Do a request and return the response with its body as sent, not decoded by the client"""
    from fastapi.testclient import TestClient

    with TestClient(app) as client:
        with client.stream("GET", "/data", headers={"Accept-Encoding": accept_encoding}) as response:
            return response, b"".join(response.iter_raw())


BIG_JSON = b'{"values": [' + b", ".join(str(i % 977).encode() for i in range(200_000)) + b"]}"


@pytest.mark.parametrize("chunks", [1, 5])
def test_brotli_compresses_json(chunks: int):
    import brotli

    response, raw = get_raw(make_app(BIG_JSON, "application/json", chunks), "br")
    assert response.headers["Content-Encoding"] == "br"
    assert "Accept-Encoding" in response.headers["Vary"]
    assert len(raw) < len(BIG_JSON)
    assert brotli.decompress(raw) == BIG_JSON


@pytest.mark.parametrize(
    "media_type",
    ["image/png", "IMAGE/PNG", "image/webp", "image/tiff", "application/netcdf", "application/octet-stream", None],
)
@pytest.mark.parametrize("chunks", [1, 5])
@pytest.mark.parametrize("accept_encoding", ["br", "gzip"])
def test_compression_skips_binary_content_types(media_type: str | None, chunks: int, accept_encoding: str):
    response, raw = get_raw(make_app(BIG_JSON, media_type, chunks), accept_encoding)
    assert "Content-Encoding" not in response.headers
    assert raw == BIG_JSON


@pytest.mark.parametrize(
    "content_type",
    [
        "application/json",
        "application/json; charset=utf-8",
        "application/prs.coverage+json",
        "application/geo+json",
        "application/javascript",
        "application/vnd.oai.openapi;version=3.0",
        "application/vnd.ogc.gml",
        "text/xml",
        "text/html; charset=utf-8",
        "text/plain",
        "text/css",
        "image/png",
        "IMAGE/PNG",
        "image/webp",
        "image/tiff",
        "application/netcdf",
        "application/octet-stream",
        "",
    ],
)
def test_exclude_list_matches_requires_encoding(content_type: str):
    """The brotli middleware uses DO_NOT_COMPRESS_CONTENT_TYPES, the redis cache uses requires_encoding: both must agree"""
    import asyncio
    from starlette.middleware.gzip import IdentityResponder
    from routers.caching_middleware import requires_encoding
    from routers.ContentTypeBasedBrotli import DO_NOT_COMPRESS_CONTENT_TYPES

    async def send(message):  # pylint: disable=unused-argument
        pass

    responder = IdentityResponder(None, 0, exclude_content_types=DO_NOT_COMPRESS_CONTENT_TYPES)
    responder.send = send
    start = {"type": "http.response.start", "status": 200, "headers": [(b"content-type", content_type.encode())]}
    asyncio.run(responder.send_with_compression(start))
    assert responder.content_type_is_excluded == (not requires_encoding({"Content-Type": content_type}))


def test_brotli_skips_small_responses():
    response, raw = get_raw(make_app(b'{"a": 1}', "application/json"), "br")
    assert "Content-Encoding" not in response.headers
    assert raw == b'{"a": 1}'


def test_gzip_fallback():
    import gzip

    response, raw = get_raw(make_app(BIG_JSON, "application/json"), "gzip")
    assert response.headers["Content-Encoding"] == "gzip"
    assert gzip.decompress(raw) == BIG_JSON


def test_brotli_compresses_large_bodies_off_the_event_loop(monkeypatch):
    """Compressing a large body on the event loop blocks all other requests and the fork server health check"""
    import threading
    from routers.ContentTypeBasedBrotli import ContentTypeBasedBrotliResponder

    threads = []
    compress_body = ContentTypeBasedBrotliResponder._compress_body

    def spy(self, body, more_body):
        threads.append((len(body), threading.current_thread()))
        return compress_body(self, body, more_body)

    monkeypatch.setattr(ContentTypeBasedBrotliResponder, "_compress_body", spy)

    small = b'{"values": [' + b"1, " * 200 + b"1]}"
    for body in (small, BIG_JSON):
        event_loop_thread = []
        app = make_app(body, "application/json")

        @app.middleware("http")
        async def remember_event_loop_thread(request, call_next):
            event_loop_thread.append(threading.current_thread())
            return await call_next(request)

        threads.clear()
        get_raw(app, "br")
        assert len(threads) == 1
        size, thread = threads[0]
        if size >= 128 * 1024:
            assert thread is not event_loop_thread[0]
        else:
            assert thread is event_loop_thread[0]
