import calendar
import json
import logging
import os
from datetime import datetime, timezone
from io import BytesIO

import brotli
import redis.asyncio as redis  # This can also be used to connect to a Redis cluster
from fastapi import BackgroundTasks, logger
from starlette.middleware.base import BaseHTTPMiddleware
from starlette.responses import Response

from .ContentTypeBasedBrotli import DO_NOT_COMPRESS_CONTENT_TYPES, brotli_compress, brotli_decompress

ADAGUC_REDIS = os.environ.get("ADAGUC_REDIS")

MAX_SIZE_FOR_CACHING = 10_000_000


def requires_encoding(headers, exclude_content_types=DO_NOT_COMPRESS_CONTENT_TYPES) -> bool:
    """
    Whether a response with these headers is brotli compressed in the cache: unless its content type is in exclude_content_types,
    matched like Starlette's IdentityResponder does. "type/*" in exclude_content_types is any subtype of type.
    """
    for key, value in headers.items():
        if key.lower() == "content-type":
            # Ignore parameters like charset and compare case insensitive
            media_type = value.split(";")[0].strip().lower()
            main_type = media_type.partition("/")[0]
            return media_type not in exclude_content_types and f"{main_type}/*" not in exclude_content_types
    return False


async def get_cached_response(redis_pool, request):
    key = generate_key(request)
    redis_client = redis.Redis(connection_pool=redis_pool)
    cached = await redis_client.get(key)
    await redis_client.aclose()
    if not cached:
        return None, None, None

    entrytime = int(cached[:10].decode("utf-8"))
    currenttime = calendar.timegm(datetime.now(timezone.utc).utctimetuple())
    age = currenttime - entrytime

    headers_len = int(cached[10:16].decode("utf-8"))
    headers = json.loads(cached[16 : 16 + headers_len].decode("utf-8"))
    is_compression_needed = requires_encoding(headers)
    body = cached[16 + headers_len :]
    try:
        data = await brotli_decompress(body) if is_compression_needed else body
    except brotli.error:
        # Cached before its content type was compressed, handle as not cached
        return None, None, None
    return age, headers, data


headers_to_skip = ["x-process-time", "age"]


async def response_to_cache(redis_pool, request, headers, data, ex: int):
    key = generate_key(request)

    fixed_headers = {}
    for k in headers:
        if not k in headers_to_skip:
            fixed_headers[k] = headers[k]
    headers_json = json.dumps(fixed_headers, ensure_ascii=False).encode("utf-8")

    entrytime = f"{calendar.timegm(datetime.now(timezone.utc).utctimetuple()):10d}".encode("utf-8")
    is_compression_needed = requires_encoding(headers)
    compressed_data = await brotli_compress(data) if is_compression_needed else data
    if len(compressed_data) < MAX_SIZE_FOR_CACHING:
        redis_client = redis.Redis(connection_pool=redis_pool)
        await redis_client.set(
            key,
            entrytime + f"{len(headers_json):06d}".encode("utf-8") + headers_json + compressed_data,
            ex=ex,
        )
        await redis_client.aclose()


def has_stylesheet(request):
    """
    A STYLESHEET is a style for one request, for example from a style editor that sends a request for every change.
    Its responses are not cached: they are rarely requested again, the key holds the whole style (up to 64 KB),
    and every encoding of the same style (XML, base64, compressed) would be stored again.
    """
    return any(key.upper() == "STYLESHEET" for key in request.query_params.keys())


def generate_key(request):
    key = request.url.path.encode("utf-8")
    if len(request["query_string"]) > 0:
        key += b"?" + request["query_string"]
    # Add Host: and/or x-forwarded-host headers to cache key to prevent cache-poisoning
    for n, h in request.headers.items():
        if n.lower() in ["host", "x-forwarded-host", "x-forwarded-prefix", "x-forwarded-proto", "x-forwarded-port"]:
            key += bytes(h, encoding="UTF-8")
    return key


# pylint: disable=too-few-public-methods
class CachingMiddleware(BaseHTTPMiddleware):
    shortcut = True

    def __init__(self, app):
        super().__init__(app)
        if "ADAGUC_REDIS" in os.environ:
            self.shortcut = False
            self.redis_pool = redis.ConnectionPool.from_url(ADAGUC_REDIS)

    async def dispatch(self, request, call_next):
        # Only GET: the key is the url, so the response to a request with a body would be served for the url alone
        if self.shortcut or request.method != "GET" or has_stylesheet(request):
            return await call_next(request)

        # Check if request is in cache, if so return that
        age, headers, data = await get_cached_response(self.redis_pool, request)

        if data:
            # Fix Age header
            headers["Age"] = f"{age}"
            headers["adaguc-cache"] = "hit"
            return Response(
                content=data,
                status_code=200,
                headers=headers,
                media_type=headers["content-type"],
            )

        response: Response = await call_next(request)
        if response.status_code == 200:
            if "cache-control" not in response.headers:
                response.headers["cache-control"] = "max-age=15"
            if response.headers["cache-control"] != "no-store":
                cache_control_terms = response.headers["cache-control"].split(",")
                ttl = None
                for term in cache_control_terms:
                    age_terms = term.split("=")
                    if age_terms[0].lower() == "max-age":
                        ttl = int(age_terms[1])
                        break
                if ttl is None:
                    return response

                with BytesIO() as response_body_file:
                    async for chunk in response.body_iterator:
                        response_body_file.write(chunk)
                    response_body = response_body_file.getvalue()

                tasks = BackgroundTasks()
                tasks.add_task(
                    response_to_cache,
                    redis_pool=self.redis_pool,
                    request=request,
                    headers=response.headers,
                    data=response_body,
                    ex=ttl,
                )
                response.headers["age"] = "0"
                response.headers["adaguc-cache"] = "miss"
                return Response(
                    content=response_body,
                    status_code=200,
                    headers=response.headers,
                    media_type=response.media_type,
                    background=tasks,
                )

        response.headers["adaguc-cache"] = "err"
        return response
