"""python/python_fastapi_server/routers/edr.py
Adaguc-Server OGC EDR implementation

This code uses Adaguc's OGC WMS and WCS endpoints to convert into an EDR service.

Author: Ernst de Vreede, 2023-11-23

KNMI
"""

from __future__ import annotations
import asyncio
import logging
import multiprocessing
import os
import re
from concurrent.futures import ProcessPoolExecutor
from concurrent.futures.process import BrokenProcessPool
import time
from typing_extensions import Annotated

from covjson_pydantic.coverage import Coverage, CoverageCollection
from fastapi import Query, Request, APIRouter, Response

from .utils.edr_exception import EdrException, exc_failed_call

from .covjsonresponse import CovJSONResponse
from .utils.edr_utils import (
    get_custom,
    get_dataset_from_collection,
    get_instance,
    get_parameters,
    get_vertical_query,
    instance_to_iso,
    encode_native_query,
    propagate_data_headers,
    get_metadata,
)


from .netcdf_to_covjson import CubeParameterError, cube_responses_to_covjson, variable_of_parameter
from .utils.native_grid import MAX_POSITIONS, NATIVE_CRS, check_crs, get_native_grid_query
from .utils.ogcapi_tools import call_adaguc

router = APIRouter()

logger = logging.getLogger(__name__)
logger.debug("Starting EDR")


@router.get(
    "/collections/{collection_name}/cube",
    response_model=CoverageCollection | Coverage,
    response_class=CovJSONResponse,
    response_model_exclude_none=True,
)
async def get_collection_cube(
    collection_name: str,
    request: Request,
    response: Response,
    bbox: str,
    datetime_par: str | None = Query(default=None, alias="datetime"),
    parameter_name: Annotated[str | None, Query(alias="parameter-name", min_length=1)] = None,
    z_par: Annotated[str | None, Query(alias="z", min_length=1)] = None,
    resolution_x: Annotated[float | None, Query(gt=0, allow_inf_nan=False)] = None,
    resolution_y: Annotated[float | None, Query(gt=0, allow_inf_nan=False)] = None,
    positions_x: Annotated[int | None, Query(alias="resolution-x", ge=0, le=MAX_POSITIONS)] = None,
    positions_y: Annotated[int | None, Query(alias="resolution-y", ge=0, le=MAX_POSITIONS)] = None,
    crs: str | None = None,
) -> CovJSONResponse:
    """Returns information in EDR format for a given collection and position"""
    return await get_coll_inst_cube(
        collection_name,
        request,
        response=response,
        bbox=bbox,
        instance=None,
        datetime_par=datetime_par,
        parameter_name_par=parameter_name,
        z_par=z_par,
        resolution_x=resolution_x,
        resolution_y=resolution_y,
        positions_x=positions_x,
        positions_y=positions_y,
        crs=crs,
    )


@router.get(
    "/collections/{collection_name}/instances/{instance}/cube",
    response_model=CoverageCollection | Coverage,
    response_class=CovJSONResponse,
    response_model_exclude_none=True,
)
async def get_coll_inst_cube(
    collection_name: str,
    request: Request,
    response: Response,
    bbox: str,
    instance: str | None = None,
    datetime_par: str | None = Query(default=None, alias="datetime"),
    parameter_name_par: Annotated[str | None, Query(alias="parameter-name", min_length=1)] = None,
    z_par: Annotated[str | None, Query(alias="z", min_length=1)] = None,
    resolution_x: Annotated[float | None, Query(gt=0, allow_inf_nan=False)] = None,
    resolution_y: Annotated[float | None, Query(gt=0, allow_inf_nan=False)] = None,
    positions_x: Annotated[int | None, Query(alias="resolution-x", ge=0, le=MAX_POSITIONS)] = None,
    positions_y: Annotated[int | None, Query(alias="resolution-y", ge=0, le=MAX_POSITIONS)] = None,
    crs: str | None = None,
) -> CovJSONResponse:
    """Returns information in EDR format for a given collection, instance and position.
    With crs=native the data is returned on the grid of the source data, for example a rotated pole grid, instead of in EPSG:4326.

    resolution-x / resolution-y (EDR): the number of positions in x and y. With crs=native every n-th cell of the native
    grid, for at most that many positions, so the values stay cells of the native grid; 0 gives every cell. Otherwise the
    width and height of the EPSG:4326 grid. resolution_x / resolution_y (ADAGUC extension, not EDR): the cell size in the
    units of the crs: degrees for EPSG:4326, native units (like metres or rotated degrees) for crs=native, where it is
    rounded to a whole number of native cells. Without crs=native, x and y must be given together."""
    allowed_params = [
        "bbox",
        "datetime",
        "parameter-name",
        "z",
        "f",
        "crs",
        "resolution_x",
        "resolution_y",
        "resolution-x",
        "resolution-y",
    ]

    check_crs(crs, allow_native=True, query_type="cube")
    # A resolution-x or resolution-y of 0 means the default resolution, the same as leaving it out
    positions_x = positions_x or None
    positions_y = positions_y or None
    if (resolution_x is not None or resolution_y is not None) and (positions_x is not None or positions_y is not None):
        raise exc_failed_call("Use either resolution-x and resolution-y (number of positions) or resolution_x and resolution_y (cell size)")
    # EPSG:4326 output needs both a width and a height, or both a cell size in x and y. With crs=native an axis without
    # them keeps every cell.
    if crs != NATIVE_CRS and (positions_x is None) != (positions_y is None):
        raise exc_failed_call("resolution-x and resolution-y must be given together without crs=native (0 is the same as leaving them out)")
    if crs != NATIVE_CRS and (resolution_x is None) != (resolution_y is None):
        raise exc_failed_call("resolution_x and resolution_y must be given together without crs=native")

    metadata = await get_metadata(collection_name, response=response)

    dataset_name = get_dataset_from_collection(metadata, collection_name)
    instance = get_instance(metadata, collection_name, instance)
    parameter_names = get_parameters(metadata, collection_name, parameter_name_par)

    custom_dims = get_custom(
        request.query_params,
        allowed_params,
    )

    logger.info("callADAGUC by dataset")

    translate_names = get_translate_names(metadata[collection_name])
    translate_dims = get_translate_dims(metadata[collection_name])

    datetime_arg = datetime_par
    if datetime_par is None:
        datetime_arg = "*"
    max_cells = get_max_cells()
    queries: dict[str, dict] = {}
    for parameter_name in parameter_names:
        vertical_dim = get_vertical_query(metadata, collection_name, parameter_name, z_par)

        query = {
            "dataset": dataset_name,
            "service": "wcs",
            "version": "1.1.1",
            "request": "getcoverage",
            "format": "NetCDF4",
            "crs": "EPSG:4326",
            "bbox": bbox,
            "time": datetime_arg,
        }
        if instance:
            query["dim_reference_time"] = instance_to_iso(instance)
        if crs == NATIVE_CRS:
            gridspec = metadata[collection_name][parameter_name]["layer"].get("gridspec")
            query.update(get_native_grid_query(gridspec, bbox, positions_x, positions_y, resolution_x, resolution_y))
        elif positions_x is not None and positions_y is not None:
            query.update(width=positions_x, height=positions_y)
        elif resolution_x is not None and resolution_y is not None:
            query.update(get_cellsize_query(bbox, resolution_x, resolution_y))
        query.update(term.split("=", 1) for term in [*custom_dims, vertical_dim] if term)
        if max_cells is not None:
            query["maxcells"] = max_cells
        queries[parameter_name] = query

    responses, status = await get_coverages(queries, metadata[collection_name], response)

    if len(responses) == 0:
        raise exc_failed_call(f"cube call failed for parameters {','.join(parameter_names)} [{status}]")
    try:
        body = await convert_in_process(responses, metadata[collection_name], translate_names, translate_dims, parameter_names)
    except CubeParameterError as exc:
        # adaguc-server can refuse a request (like a grid above its size limit) with an error message instead of NetCDF
        raise exc_failed_call(f"cube call failed for parameter {exc}") from exc
    if body is None:
        raise exc_failed_call(f"cube call failed for parameters {','.join(parameter_names)} [{status}]")
    return CovJSONResponse(body, headers=response.headers)


def get_max_cells() -> int | None:
    """
    The largest number of values that a cube query returns for a parameter: ADAGUC_EDR_CUBE_MAX_CELLS, a whole number
    of at least 1. The values of a parameter are its positions in x times those in y, for every time step, level and
    other dimension value. Not set: no limit. Another value is ignored, with a warning in the log: a wrong value must
    not stop the server from starting, so it is read here and not when this module is imported.
    """
    value = os.environ.get("ADAGUC_EDR_CUBE_MAX_CELLS", "").strip()
    if value == "":
        return None
    try:
        max_cells = int(value)
    except ValueError:
        max_cells = 0
    if max_cells < 1:
        logger.warning("Ignoring ADAGUC_EDR_CUBE_MAX_CELLS=%s, expected a whole number of at least 1. Cube queries have no limit.", value)
        return None
    return max_cells


# What adaguc-server answers to a WCS request with MAXCELLS for a coverage with more cells, see CNetCDFDataWriter::init
ABOVE_MAX_CELLS = re.compile(rb"The coverage of \[(.*?)\] has (\d+) cells \((\d+) x (\d+) cells for (\d+) time steps.*?more than the maximum of (\d+) cells")


def raise_when_above_max_cells(wcs_response: bytes | None, parameter_names: list[str], collection_metadata: dict):
    """
    Raises an HTTP 413 when adaguc-server refused the WCS request of these parameters because one of them has more
    values than ADAGUC_EDR_CUBE_MAX_CELLS, with what was asked for and what the limit is: OGC API EDR asks for a message
    that explains the limit.
    """
    found = ABOVE_MAX_CELLS.search(wcs_response or b"")
    if found is None:
        return
    variable = found.group(1).decode("utf-8", errors="replace")
    cells, positions_x, positions_y, steps, max_cells = (int(value) for value in found.groups()[1:])
    parameter_name = next((name for name in parameter_names if variable_of_parameter(collection_metadata, name) == variable), parameter_names[0])
    raise EdrException(
        code=413,
        description=(
            f"The cube of parameter {parameter_name} has {cells} values: {positions_x} x {positions_y} positions for {steps} time steps, levels "
            f"or other dimension values. That is more than the maximum of {max_cells} values for a parameter of a cube query. "
            "Ask for a smaller bbox, for fewer time steps or levels, or for fewer positions with resolution-x and resolution-y."
        ),
    )


def group_parameters(queries: dict[str, dict], collection_metadata: dict) -> list[list[str]]:
    """
    The parameters of a cube query, in groups that adaguc-server can return in one WCS request: one NetCDF file with a
    variable for each parameter. The parameters of a model are often in the same files; one request opens each of those
    files once for all its parameters, where a request for each parameter opens them again for every parameter.

    Parameters are in the same group when the WCS request for them is the same but for the name of the coverage: the
    same grid, time steps, levels and other dimensions. A parameter is in a group of its own when its layer has more
    than one variable (like wind components), or the variable of another parameter of the group (like the wind speed
    in two units): the variables of a NetCDF file have the names of the variables of the layers.
    """
    groups: list[tuple[dict, list[str], set[str]]] = []
    for parameter_name, query in queries.items():
        variable = variable_of_parameter(collection_metadata, parameter_name)
        group = None
        if variable is not None:
            group = next((group for group in groups if group[0] == query and group[2] and variable not in group[2]), None)
        if group is None:
            # A parameter that cannot share a file has no variables to share one with: nothing joins its group
            groups.append((query, [parameter_name], {variable} if variable is not None else set()))
        else:
            group[1].append(parameter_name)
            group[2].add(variable)
    return [parameter_names for _, parameter_names, _ in groups]


def is_netcdf(body: bytes | None) -> bool:
    """The body of a response is a NetCDF file, and not a message of adaguc-server about what went wrong"""
    return body is not None and (body[:4] == b"\x89HDF" or body[:3] == b"CDF")


async def get_coverages(queries: dict[str, dict], collection_metadata: dict, response: Response) -> tuple[list[tuple[list[str], bytes]], int]:
    """
    The NetCDF of the parameters of a cube query, each with the names of the parameters in it, and the status of the
    last WCS request. The parameters of a group (see group_parameters) are asked for in one WCS request. When
    adaguc-server cannot put them in one file, each parameter of the group is asked for on its own. A parameter
    without data is left out.
    """
    responses: list[tuple[list[str], bytes]] = []
    status = 0

    async def get_coverage(parameter_names: list[str]) -> bool:
        nonlocal status
        query = queries[parameter_names[0]] | {"coverage": ",".join(parameter_names)}
        start = time.time()
        status, wcs_response, headers = await call_adaguc(url=encode_native_query(query))
        logger.info("status: %d [%f]", status, time.time() - start)
        if not is_netcdf(wcs_response):
            raise_when_above_max_cells(wcs_response, parameter_names, collection_metadata)
        together = len(parameter_names) > 1
        if together and (status != 0 or not is_netcdf(wcs_response)):
            # Not in one file: each parameter is asked for on its own
            return False
        propagate_data_headers(response, headers)
        if status != 0:
            return False
        responses.append((parameter_names, wcs_response))
        return True

    for parameter_names in group_parameters(queries, collection_metadata):
        if not await get_coverage(parameter_names) and len(parameter_names) > 1:
            for parameter_name in parameter_names:
                await get_coverage([parameter_name])
    return responses, status


# Converting a large cube to CoverageJSON is Python work of seconds that holds the GIL: on the event loop, or on a thread of
# this process, it would hold up all other requests. It runs in a small pool of processes instead, made at the first cube.
DEFAULT_CONVERSION_PROCESSES = 2
_conversion_pool: ProcessPoolExecutor | None = None


def get_conversion_processes() -> int:
    """
    The number of processes of the conversion pool: ADAGUC_EDR_CONVERSION_PROCESSES, a whole number of at least 1.
    Not set, or another value: 2. A wrong value must not stop the server from starting, so it is read here and not when
    this module is imported.
    """
    value = os.environ.get("ADAGUC_EDR_CONVERSION_PROCESSES", "").strip()
    if value == "":
        return DEFAULT_CONVERSION_PROCESSES
    try:
        processes = int(value)
    except ValueError:
        processes = 0
    if processes < 1:
        logger.warning("Ignoring ADAGUC_EDR_CONVERSION_PROCESSES=%s, expected a whole number of at least 1. Using %d.", value, DEFAULT_CONVERSION_PROCESSES)
        return DEFAULT_CONVERSION_PROCESSES
    return processes


def make_conversion_pool() -> ProcessPoolExecutor:
    """
    The pool of processes for convert_in_process. Its processes are started by a fork server, also on Python versions
    where forking this process is the default: this process has threads by then (like the one that compresses large
    responses), and a fork of a process with threads can start with a lock that another thread held, and wait for it
    forever.
    """
    return ProcessPoolExecutor(max_workers=get_conversion_processes(), mp_context=multiprocessing.get_context("forkserver"))


async def convert_in_process(
    responses: list[tuple[str | list[str], bytes]], collection_metadata: dict, translate_names: dict, translate_dims: dict, parameter_order: list[str] | None = None
) -> bytes | None:
    """
    cube_responses_to_covjson in the conversion pool. A pool of which a process died (for example killed for using too
    much memory) is made again; the requests that were waiting for it get a 500, not a 400: they were valid.
    """
    global _conversion_pool  # pylint: disable=global-statement
    if _conversion_pool is None:
        _conversion_pool = make_conversion_pool()
    pool = _conversion_pool
    try:
        return await asyncio.get_running_loop().run_in_executor(pool, cube_responses_to_covjson, responses, collection_metadata, translate_names, translate_dims, parameter_order)
    except BrokenProcessPool as exc:
        if _conversion_pool is pool:
            _conversion_pool = None
        raise EdrException(code=500, description="cube conversion failed") from exc


def get_cellsize_query(bbox: str, resolution_x: float, resolution_y: float) -> dict:
    """
    WCS parameters for a cell size (resolution_x/resolution_y) in the units of the bbox. A cell size larger than the bbox
    gives one cell, as with crs=native; without this adaguc-server rounds the number of cells down to 0 and returns an
    empty grid. An invalid bbox is left for adaguc-server to refuse.
    """
    try:
        x_min, y_min, x_max, y_max = (float(value) for value in bbox.split(","))
    except ValueError:
        return {"resx": resolution_x, "resy": resolution_y}
    width, height = abs(x_max - x_min), abs(y_max - y_min)
    # A bbox without a width or height is also left for adaguc-server
    return {
        "resx": min(resolution_x, width) if width > 0 else resolution_x,
        "resy": min(resolution_y, height) if height > 0 else resolution_y,
    }


def get_translate_names(metadata: dict) -> dict:
    translate_names = {}
    for layer_name in metadata:
        if "dims" in metadata[layer_name] and metadata[layer_name]["dims"] is not None:
            var_name = metadata[layer_name]["layer"]["variables"][0]["variableName"]
            translate_names[var_name] = layer_name
    return translate_names


def get_translate_dims(metadata: dict) -> dict:
    translate_dims = {}
    for layer_name in metadata:
        if "dims" in metadata[layer_name] and metadata[layer_name]["dims"] is not None:
            for dim_name in metadata[layer_name]["dims"]:
                dim_cdfname = metadata[layer_name]["dims"][dim_name]["cdfName"]
                translate_dims[dim_cdfname] = dim_name
    return translate_dims
