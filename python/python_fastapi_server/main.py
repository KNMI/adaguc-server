"""Main file where FastAPI is defined and started"""

from contextlib import asynccontextmanager
import logging
import os
import time
import uvicorn
from fastapi import FastAPI, Request, Response
from fastapi.middleware.cors import CORSMiddleware
from fastapi.middleware.trustedhost import TrustedHostMiddleware
from asgi_logger import AccessLoggerMiddleware

from middleware.x_forwarded_headers import ForwardedHostAndPrefixMiddleware
from routers.utils.utils import get_base_url, get_externaladdress
from routers.ContentTypeBasedBrotli import ContentTypeBasedBrotli
from routers.autowms import autowms_router
from routers.edr import edrApiApp
from routers.ogcapi import ogcApiApp
from routers.opendap import opendapRouter
from routers.wmswcs import MAX_REQUEST_HEAD_BYTES, testadaguc, wmsWcsRouter
from routers.caching_middleware import CachingMiddleware
from configure_logging import configure_logging
from fork_server_supervisor import ForkServerSupervisor
from adaguc.fork_settings import is_fork_enabled

configure_logging(logging)

logger = logging.getLogger(__name__)


@asynccontextmanager
async def lifespan(app: FastAPI):
    """
    This method starts the ForkServerSupervisor class, which checks if the fork server mother process is still alive.
    Nothing extra happens if the fork server is not enabled (through `ADAGUC_FORK_ENABLE`)
    """

    fork_supervisor = None

    if is_fork_enabled():
        fork_supervisor = ForkServerSupervisor()
        await fork_supervisor.start_monitoring()

    yield

    if fork_supervisor:
        await fork_supervisor.stop_monitoring()


app = FastAPI(redirect_slashes=False, lifespan=lifespan)

# Set uvicorn access log format using middleware
ACCESS_LOG_FORMAT = 'accesslog %(h)s ; %(t)s ; %(H)s ; %(m)s ; %(U)s ; %(q)s ; %(s)s ; %(M)s ; "%(a)s"'


logging.getLogger("uvicorn.access").handlers.clear()
app.add_middleware(AccessLoggerMiddleware, format=ACCESS_LOG_FORMAT)
logging.getLogger("access").propagate = False


@app.middleware("http")
async def add_hsts_header(request: Request, call_next):
    """Middleware to HTTP Strict Transport Security (HSTS) header"""
    response = await call_next(request)
    if request.scope["scheme"] == "https":
        response.headers["Strict-Transport-Security"] = "max-age=31536000; includeSubDomains"
        response.headers["X-Content-Type-Options"] = "nosniff"
        response.headers["Content-Security-Policy"] = "default-src 'self'"

    return response


allowed_hosts = os.environ.get("ADAGUC_TRUSTED_HOSTS")

external_address = get_externaladdress()
logger.info("ENV EXTERNALADDRESS was set to : %s", external_address)

if external_address is None:
    # TrustedHostMiddleware is added if allowed_hosts is set (but skipped for /healthcheck call)
    if allowed_hosts is not None and len(allowed_hosts) > 0:
        app.add_middleware(TrustedHostMiddleware, allowed_hosts=[host.strip() for host in allowed_hosts.split(",")])

    app.add_middleware(ForwardedHostAndPrefixMiddleware, trusted_hosts=os.environ.get("ADAGUC_TRUSTED_PROXIES", "127.0.0.1"))

if "ADAGUC_REDIS" in os.environ:
    app.add_middleware(CachingMiddleware)


@app.middleware("http")
async def allow_healthcheck(req: Request, call_next):
    if req.url.path == "/healthcheck":
        response = Response("OK")
    else:
        response = await call_next(req)
    return response


@app.middleware("http")
async def add_process_time_header(request: Request, call_next):
    """Middle ware to at X-Process-Time to each request"""
    start_time = time.time()
    response = await call_next(request)
    # Log the X-Trace-Timings so we can monitor timings of the server
    if "X-Trace-Timings" in response.headers:
        logger.log(35, str(request.query_params) + response.headers["X-Trace-Timings"])
    process_time = time.time() - start_time
    response.headers["X-Process-Time"] = str(process_time)
    return response


app.add_middleware(ContentTypeBasedBrotli, gzip_fallback=True)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["*"],
    allow_headers=["*"],
)


@app.get("/")
async def root():
    """Root page"""
    return {"message": "ADAGUC server base URL, use /wms, /wcs, /autowms, /adagucopendap or /ogcapi"}


app.mount("/ogcapi", ogcApiApp)
app.mount("/edr", edrApiApp)

app.include_router(wmsWcsRouter)
app.include_router(autowms_router)
app.include_router(opendapRouter)

# EDR for the datasets of a bucket (S3Bucket): /<name of the bucket>/edr/. After the other routes: it matches any first part.
app.mount("/{dataset_folder}/edr", edrApiApp)

logging.info("Starting server on 0.0.0.0")

if __name__ == "__main__":
    testadaguc()
    uvicorn.run(
        app="main:app",
        host="0.0.0.0",
        port=8080,
        reload=True,
        proxy_headers=True,
        h11_max_incomplete_event_size=MAX_REQUEST_HEAD_BYTES,
    )
