from fastapi import Response
from pydantic import BaseModel

# The media type of the OGC CoverageJSON standard, which OGC API EDR 1.2 names too. Before it became a standard,
# CoverageJSON had application/prs.coverage+json, which is still accepted as value of the f parameter.
COVERAGEJSON_MEDIA_TYPE = "application/vnd.cov+json"
COVERAGEJSON_FORMATS = ("CoverageJSON", COVERAGEJSON_MEDIA_TYPE, "application/prs.coverage+json")


class CovJSONResponse(Response):
    media_type = COVERAGEJSON_MEDIA_TYPE


def create_coveragejson_response(coverage: BaseModel, response: Response | None = None) -> CovJSONResponse:
    """Serialize a constructed Pydantic model, otherwise Pydantic uses the slower json.dumps.
    Setting headers is necessary to preserve Cache-Control and X-Trace-Timings"""
    headers = response.headers if response is not None else None
    return CovJSONResponse(coverage.model_dump_json(exclude_none=True, by_alias=True), headers=headers)
