"""Middleware that brotli compresses responses, depending on their content type, with gzip as fallback"""

import anyio
import anyio.lowlevel
import anyio.to_thread
from adaguc.CGIRunner import MAX_PARALLEL_PROCESSES
from brotli import Compressor
from starlette.datastructures import Headers
from starlette.middleware.gzip import GZipResponder, IdentityResponder
from starlette.types import ASGIApp, Message, Receive, Scope, Send
from .is_br_encoding_needed import requires_encoding

# The default level 9 is about ten times slower than 6 for a few percent smaller responses, e.g. 2.6s instead of 0.23s for 13MB of CoverageJSON
GZIP_COMPRESSLEVEL = 6

# Quality 5 is about two times slower than 4 for a percent smaller responses, e.g. 0.35s instead of 0.18s for 17MB of JSON numbers
BROTLI_QUALITY = 4

# Responses smaller than this number of bytes are not compressed
MINIMUM_SIZE = 400

# Body chunks from this size on are compressed in a worker thread, like Starlette does for gzip. Compressing them on the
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
    """Brotli compresses responses whose content type needs it, see requires_encoding. Large body chunks are compressed in a
    worker thread, so the event loop stays free. Brotli releases the GIL while it compresses."""

    content_encoding = "br"

    def __init__(
        self,
        app: ASGIApp,
        minimum_size: int,
        quality: int,
        thread_minimum_size: int = BROTLI_THREAD_MINIMUM_SIZE,
    ) -> None:
        # The content type check is done by requires_encoding, not by the exclude list of IdentityResponder
        super().__init__(app, minimum_size, exclude_content_types=())
        self.quality = quality
        self.thread_minimum_size = thread_minimum_size
        self._compressor: Compressor | None = None

    async def send_with_compression(self, message: Message) -> None:
        if message["type"] == "http.response.start" and not requires_encoding(Headers(raw=message.get("headers", []))):
            # Send this response as it is, like IdentityResponder does for an excluded content type
            self.content_type_is_excluded = True
            await self.send(message)
            return
        await super().send_with_compression(message)

    async def apply_compression(self, body: bytes, *, more_body: bool) -> bytes:
        if len(body) >= self.thread_minimum_size:
            return await anyio.to_thread.run_sync(self._compress_body, body, more_body, limiter=_get_brotli_capacity_limiter())
        return self._compress_body(body, more_body)

    def _compress_body(self, body: bytes, more_body: bool) -> bytes:
        if self._compressor is None:
            self._compressor = Compressor(quality=self.quality)
        if more_body:
            return self._compressor.process(body) + self._compressor.flush()
        return self._compressor.process(body) + self._compressor.finish()


class ContentTypeBasedBrotli:
    """Brotli compresses responses whose content type needs it, see requires_encoding. Clients that do not accept brotli get
    gzip. Responses smaller than MINIMUM_SIZE bytes are not compressed."""

    def __init__(self, app: ASGIApp) -> None:
        self.app = app

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            return await self.app(scope, receive, send)
        accepted_encodings = get_accepted_encodings(Headers(scope=scope))
        if "br" in accepted_encodings:
            br_responder = ContentTypeBasedBrotliResponder(self.app, MINIMUM_SIZE, quality=BROTLI_QUALITY)
            await br_responder(scope, receive, send)
            return
        if "gzip" in accepted_encodings:
            gzip_responder = GZipResponder(self.app, MINIMUM_SIZE, compresslevel=GZIP_COMPRESSLEVEL)
            await gzip_responder(scope, receive, send)
            return
        await self.app(scope, receive, send)
