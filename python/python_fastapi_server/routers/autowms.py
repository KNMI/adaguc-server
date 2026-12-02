"""autoWmsRouter"""

import logging
import os
from urllib.parse import quote, urlencode

from adaguc.CGIRunner import HTTP_STATUSCODE_404_NOT_FOUND
from adaguc.CGIRunner import HTTP_STATUSCODE_422_UNPROCESSABLE_ENTITY
from fastapi import APIRouter, HTTPException, Request, Response

from .setup_adaguc import setup_adaguc
from .utils.utils import get_base_url

autowms_router = APIRouter(responses={404: {"description": "Not found"}})

logger = logging.getLogger(__name__)


@autowms_router.get("/autowms")
async def handle_autowms(req: Request, request: str | None = None, path: str | None = None) -> Response:
    """
    Lists the datasets, and the files in the directories and buckets of <AutoResource>, to browse them like a file system.
    The listing is made by adaguc-server itself, with SERVICE=AUTOWMS&REQUEST=GETFILES&PATH=<path>: it lists what it can serve.
    """
    if request is None or path is None:
        raise HTTPException(
            status_code=400,
            detail="Mandatory parameters [request] and or [path] are missing",
        )

    adaguc_instance = setup_adaguc()
    adagucenv = {
        # The listed datasets and files get a link to their WMS on this address
        "ADAGUC_ONLINERESOURCE": get_base_url(req) + "adagucserver?",
        "ADAGUC_DB": os.getenv("ADAGUC_DB", "user=adaguc password=adaguc host=localhost dbname=adaguc"),
    }
    query_string = urlencode({"service": "autowms", "request": request, "path": path}, quote_via=quote)
    status, data, headers = await adaguc_instance.runADAGUCServer(query_string, env=adagucenv, showLogOnError=False, showLog=False)

    logfile = adaguc_instance.getLogFile()
    adaguc_instance.removeLogFile()
    if len(logfile) > 0:
        logger.info(":\n%s", logfile)

    if status == HTTP_STATUSCODE_422_UNPROCESSABLE_ENTITY:
        raise HTTPException(status_code=400, detail="Invalid request or path")
    if status == HTTP_STATUSCODE_404_NOT_FOUND:
        raise HTTPException(status_code=404, detail="Path not found")
    # A listing is JSON. Anything else is an error message of adaguc-server, like when a bucket cannot be listed.
    is_json = any(header.replace(" ", "").lower().startswith("content-type:application/json") for header in headers)
    if status != 0 or not is_json:
        logger.error("Unable to list [%s], adaguc-server status code was %d", path, status)
        raise HTTPException(status_code=500, detail="Unable to list path")

    return Response(content=data, media_type="application/json", status_code=200)
