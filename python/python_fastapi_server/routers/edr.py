"""python/python_fastapi_server/routers/edr.py
Adaguc-Server OGC EDR implementation

This code uses Adaguc's OGC WMS and WCS endpoints to convert into an EDR service.

Author: Ernst de Vreede, 2023-11-23

KNMI
"""

import logging
import traceback

from edr_pydantic.capabilities import (
    ConformanceModel,
    Contact,
    LandingPageModel,
    Provider,
)
from edr_pydantic.collections import Collection, Collections
from edr_pydantic.link import Link
from fastapi import FastAPI, Request, Response
from fastapi.exceptions import RequestValidationError
from fastapi.openapi.utils import get_openapi
from fastapi.responses import JSONResponse

from .edr_cube import router as cube_router
from .utils.edr_exception import EdrException, exc_unknown_collection
from .edr_locations import router as locations_router
from .edr_position import router as position_router
from .edr_instances import router as instances_router
from .edr_trajectory import router as trajectory_router

from .utils.edr_utils import generate_max_age, get_collectioninfo_from_md, get_instance, get_metadata
from .utils.utils import get_base_url

logger = logging.getLogger(__name__)
logger.debug("Starting EDR")

edrApiApp = FastAPI(redirect_slashes=False, debug=False)
edrApiApp.include_router(cube_router)
edrApiApp.include_router(position_router)
edrApiApp.include_router(trajectory_router)
edrApiApp.include_router(locations_router)
edrApiApp.include_router(instances_router)


@edrApiApp.exception_handler(EdrException)
async def edr_exception_handler(_, exc: EdrException):
    """
    Handler for EDR exceptions
    """

    return JSONResponse(
        status_code=exc.status_code,
        content={"code": str(exc.status_code), "description": exc.detail},
    )


@edrApiApp.exception_handler(RequestValidationError)
async def edr_validation_exception_handler(_, exc: RequestValidationError):
    """
    A query parameter with an invalid value, like resolution-x=-1, returns 400 as EDR expects (instead of FastAPI's 422),
    in the same format as the other EDR errors
    """
    problems = []
    for error in exc.errors():
        location = error.get("loc", ())
        name = location[-1] if len(location) > 1 else ".".join(str(part) for part in location)
        problems.append(f"{name}: {error.get('msg', 'invalid value')}")
    return JSONResponse(
        status_code=400,
        content={"code": "400", "description": "Invalid query parameter " + "; ".join(problems)},
    )


@edrApiApp.get("/collections", response_model=Collections, response_model_exclude_none=True)
@edrApiApp.get("/collections/", response_model=Collections, response_model_exclude_none=True)
async def rest_get_edr_collections(request: Request, response: Response):
    """
    GET /collections, returns all available collections
    """
    links: list[Link] = []
    base_url = get_base_url(request)
    collection_url = base_url + "edr/collections"
    self_link = Link(href=collection_url, rel="self", type="application/json")

    links.append(self_link)
    collections: list[Collection] = []
    ttl_set = set()
    metadata = await get_metadata(response=response)

    for dataset_name in metadata.keys():
        try:
            colls = get_collectioninfo_from_md(metadata[dataset_name], dataset_name, base_url)
            if colls:
                collections.extend(colls)
            else:
                logger.warning("Unable to parse WMS GetMetadata for %s", dataset_name)
        except Exception:
            print("ERR", dataset_name, traceback.format_exc())
    collections_data = Collections(links=links, collections=collections)
    if ttl_set:
        response.headers["cache-control"] = generate_max_age(min(ttl_set))
    return collections_data


@edrApiApp.get(
    "/collections/{collection_name}",
    response_model=Collection,
    response_model_exclude_none=True,
)
# Slash redirects are disabled for the app, so the URL with a trailing slash needs its own route
@edrApiApp.get(
    "/collections/{collection_name}/",
    response_model=Collection,
    response_model_exclude_none=True,
)
async def rest_get_edr_collection_by_id(collection_name: str, req: Request, response: Response):
    """
    GET Returns the most recent EDR collection for given collection id
    """

    base_url = get_base_url(req)

    # Query metadata to find last reference time
    metadata = await get_metadata(collection_name, response=response)
    instance = get_instance(metadata, collection_name)

    # Query metadata again with the most recent reference time, so time.values matches the reference time
    # TODO: it would be good if we can prevent the extra call to metadata.
    metadata = await get_metadata(collection_name, instance, response=response)
    collection = get_collectioninfo_from_md(metadata[collection_name], collection_name, base_url)[0]

    if collection is None:
        raise exc_unknown_collection(collection_name)

    return collection


@edrApiApp.get("/", response_model=LandingPageModel, response_model_exclude_none=True)
async def rest_get_edr_landing_page(request: Request):
    """
    GET / : Index of EDR service
    """
    cfg = set_edr_config()
    contact = Contact(**cfg["contact"])
    provider = Provider(**cfg["provider"])

    description = cfg.get("description")
    title = cfg.get("title")
    keywords = cfg.get("keywords")

    base_url = get_base_url(request)
    # The landing page is /edr/, with a trailing slash: /edr is not routed
    landingpage_url = f"{base_url}edr/"
    conformance_url = f"{base_url}edr/conformance"
    collections_url = f"{base_url}edr/collections"
    openapi_url = f"{base_url}edr/api"

    links: list[Link] = []
    link = Link(href=landingpage_url, rel="self", type="application/json")
    links.append(link)
    links.append(Link(href=conformance_url, rel="conformance", type="application/json"))
    links.append(Link(href=collections_url, rel="data", type="application/json"))
    links.append(
        Link(
            href=openapi_url,
            rel="service-desc",
            type="application/vnd.oai.openapi+json;version=3.0",
        )
    )

    landing_page = LandingPageModel(
        links=links,
        contact=contact,
        provider=provider,
        keywords=keywords,
        description=description,
        title=title,
    )
    return landing_page


conformance = ConformanceModel(
    conformsTo=[
        "http://www.opengis.net/spec/ogcapi-edr-1/1.0/conf/core",
        "http://www.opengis.net/spec/ogcapi-common-1/1.0.conf/core",
        "http://www.opengis.net/spec/ogcapi-common-2/1.0/conf/collections",
        "http://www.opengis.net/spec/ogcapi-edr-1/1.0/conf/oas30",
        "http://www.opengis.net/spec/ogcapi-edr-1/1.0/conf/geojson",
        "http://www.opengis.net/spec/ogcapi-edr-1/1.0/conf/queries",
    ]
)


@edrApiApp.get(
    "/api",
)
def get_fixed_api():
    """
    Fix the API! This is needed for the OGC conformance tests.
    """
    return get_edr_openapi()


def get_edr_openapi() -> dict:
    """
    The OpenAPI document of the EDR service. FastAPI describes a query parameter with an invalid value as a 422 with its
    own error format, but EDR returns a 400 in the EDR error format (see edr_validation_exception_handler).
    """
    if edrApiApp.openapi_schema is None:
        api = get_openapi(
            title=edrApiApp.title,
            version=edrApiApp.version,
            routes=edrApiApp.routes,
        )
        for path, path_item in api.get("paths", {}).items():
            for operation in path_item.values():
                responses = operation.get("responses", {}) if isinstance(operation, dict) else {}
                if responses.pop("422", None) is not None:
                    responses["400"] = {
                        "description": "A query parameter is missing or has an invalid value",
                        "content": {"application/json": {"schema": {"$ref": "#/components/schemas/EdrError"}}},
                    }
                    if path.endswith("/cube"):
                        # Only when the server has a limit, see get_max_cells in edr_cube.py
                        responses["413"] = {
                            "description": "The cube has more values than this server returns for a parameter",
                            "content": {"application/json": {"schema": {"$ref": "#/components/schemas/EdrError"}}},
                        }
        schemas = api.setdefault("components", {}).setdefault("schemas", {})
        schemas.pop("HTTPValidationError", None)
        schemas.pop("ValidationError", None)
        schemas["EdrError"] = {
            "title": "EdrError",
            "type": "object",
            "required": ["code", "description"],
            "properties": {"code": {"type": "string"}, "description": {"type": "string"}},
        }
        edrApiApp.openapi_schema = api
    return edrApiApp.openapi_schema


edrApiApp.openapi = get_edr_openapi


@edrApiApp.get("/conformance", response_model=ConformanceModel)
async def rest_get_edr_conformance():
    """
    GET /conformance: EDR Conformanc endpoint
    """
    return conformance


def set_edr_config():
    """
    Returns metadata for the EDR service
    """
    config = {}
    config["contact"] = {"email": "gstf@knmi.nl"}
    config["provider"] = {"name": "KNMI", "url": "https://www.knmi.nl"}
    config["keywords"] = ["OGCAPI EDR"]
    config["description"] = "EDR service for ADAGUC datasets"
    config["title"] = "ADAGUC OGCAPI EDR"
    return config
