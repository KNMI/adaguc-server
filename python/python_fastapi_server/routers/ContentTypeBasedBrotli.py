"""Middleware that brotli compresses responses, depending on their content type, with gzip as fallback"""

import anyio
import anyio.lowlevel
import anyio.to_thread
import brotli
from adaguc.CGIRunner import MAX_PARALLEL_PROCESSES
from starlette.datastructures import Headers
from starlette.middleware.gzip import GZipResponder, IdentityResponder
from starlette.types import ASGIApp, Receive, Scope, Send

# The default level 9 is about ten times slower than 6 for a few percent smaller responses, e.g. 2.6s instead of 0.23s for 13MB of CoverageJSON
GZIP_COMPRESSLEVEL = 6

# Quality 5 is about two times slower than 4 for a percent smaller responses, e.g. 0.35s instead of 0.18s for 17MB of JSON numbers
BROTLI_QUALITY = 4

# Responses smaller than this number of bytes are not compressed
MINIMUM_SIZE = 400

# Binary response content types, mostly set by the adaguc-server executable, that are not compressed: it hardly makes them smaller.
DO_NOT_COMPRESS_CONTENT_TYPES = (
    "application/netcdf",
    "application/octet-stream",
    "image/*",
    "",  # No content type
    # Not sent by adaguc-server, but a WCSFormat mimetype can be anything
    "application/x-netcdf",
    "application/zip",
    "application/gzip",
    "application/x-gzip",
    "application/pdf",
    "video/*",
    "audio/*",
    "font/*",
)

# Bodies and body chunks from this size on are compressed in a worker thread, like Starlette does for gzip. Compressing them on the
# event loop stalls every other request and the fork server health check, which then restarts a healthy fork server.
BROTLI_THREAD_MINIMUM_SIZE = 128 * 1024

_brotli_capacity_limiter: anyio.lowlevel.RunVar[anyio.CapacityLimiter] = anyio.lowlevel.RunVar("_brotli_capacity_limiter")


def _get_brotli_capacity_limiter() -> anyio.CapacityLimiter:
    """The capacity limiter for brotli compression in worker threads, separate from AnyIO's default one. Compression is CPU
    bound, so it allows as many threads as there are adaguc processes, see ADAGUC_NUMPARALLELPROCESSES."""
    try:
        return _brotli_capacity_limiter.get()
    except LookupError:
        limiter = anyio.CapacityLimiter(MAX_PARALLEL_PROCESSES)
        _brotli_capacity_limiter.set(limiter)
        return limiter


async def run_brotli(function, data: bytes, *args):
    """Calls function(data, *args) and returns its result. For data of at least BROTLI_THREAD_MINIMUM_SIZE bytes this is done in
    a worker thread, so the event loop stays free. Meant for brotli compression and decompression, which release the GIL."""
    if len(data) >= BROTLI_THREAD_MINIMUM_SIZE:
        return await anyio.to_thread.run_sync(function, data, *args, limiter=_get_brotli_capacity_limiter())
    return function(data, *args)


async def brotli_compress(data: bytes) -> bytes:
    """Brotli compresses data, in a worker thread if it is large"""
    return await run_brotli(lambda body: brotli.compress(body, quality=BROTLI_QUALITY), data)


async def brotli_decompress(data: bytes) -> bytes:
    """Decompresses brotli compressed data, in a worker thread if it is large. Raises brotli.error if data is not brotli compressed."""
    return await run_brotli(brotli.decompress, data)


def get_accepted_encodings(headers: Headers) -> set[str]:
    """The content codings of the Accept-Encoding header, like {"br", "gzip"}, in lower case and without parameters like q=0.5.
    A coding with q=0 is refused by the client, so it is left out."""
    encodings = set()
    for item in headers.get("Accept-Encoding", "").split(","):
        coding, *params = (part.strip() for part in item.split(";"))
        quality = 1.0
        for param in params:
            name, _, value = param.partition("=")
            if name.strip().lower() == "q":
                try:
                    quality = float(value)
                except ValueError:
                    pass
        if coding and quality > 0:
            encodings.add(coding.lower())
    return encodings


class ContentTypeBasedBrotliResponder(IdentityResponder):
    """Brotli compresses responses, except binary or already compressed content types, see DO_NOT_COMPRESS_CONTENT_TYPES. Large body
    chunks are compressed in a worker thread, so the event loop stays free. Brotli releases the GIL while it compresses."""

    content_encoding = "br"

    def __init__(self, app: ASGIApp) -> None:
        super().__init__(app, MINIMUM_SIZE, exclude_content_types=DO_NOT_COMPRESS_CONTENT_TYPES)
        self._compressor: brotli.Compressor | None = None

    async def apply_compression(self, body: bytes, *, more_body: bool) -> bytes:
        return await run_brotli(self._compress_body, body, more_body)

    def _compress_body(self, body: bytes, more_body: bool) -> bytes:
        if self._compressor is None:
            self._compressor = brotli.Compressor(quality=BROTLI_QUALITY)
        if more_body:
            return self._compressor.process(body) + self._compressor.flush()
        return self._compressor.process(body) + self._compressor.finish()


class ContentTypeBasedBrotli:
    """Brotli compresses responses, except binary or already compressed content types. Clients that do not accept brotli get
    gzip. Responses smaller than MINIMUM_SIZE bytes are not compressed."""

    def __init__(self, app: ASGIApp) -> None:
        self.app = app

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            return await self.app(scope, receive, send)
        accepted_encodings = get_accepted_encodings(Headers(scope=scope))
        if "br" in accepted_encodings:
            br_responder = ContentTypeBasedBrotliResponder(self.app)
            await br_responder(scope, receive, send)
            return
        if "gzip" in accepted_encodings:
            gzip_responder = GZipResponder(
                self.app, MINIMUM_SIZE, compresslevel=GZIP_COMPRESSLEVEL, exclude_content_types=DO_NOT_COMPRESS_CONTENT_TYPES
            )
            await gzip_responder(scope, receive, send)
            return
        await self.app(scope, receive, send)
