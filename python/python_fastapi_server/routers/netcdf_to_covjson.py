"""
Convert a netcdf dataset to coverage json
"""

from __future__ import annotations
import logging
from datetime import timezone
from typing import Any, List, NamedTuple
from functools import lru_cache

import netCDF4
import numpy as np
import orjson
from numpy.typing import ArrayLike
from numpy import ma
from covjson_pydantic.coverage import Coverage
from covjson_pydantic.coverage import CoverageCollection
from covjson_pydantic.domain import Domain
from covjson_pydantic.domain import DomainType
from covjson_pydantic.domain import ValuesAxis
from covjson_pydantic.ndarray import NdArrayFloat
from covjson_pydantic.observed_property import ObservedProperty
from covjson_pydantic.parameter import Parameter
from covjson_pydantic.reference_system import ReferenceSystem
from covjson_pydantic.reference_system import ReferenceSystemConnectionObject
from covjson_pydantic.unit import Symbol
from covjson_pydantic.unit import Unit
from pydantic import AwareDatetime
from pydantic import BaseModel

from pyproj import CRS
from pyproj.exceptions import CRSError

from .utils.edr_utils import SYMBOL_TYPE_URL
from .utils.native_grid import get_crs, get_epsg

logger = logging.getLogger(__name__)
logger.setLevel(logging.INFO)

VOCAB_ENDPOINT_URL = "https://vocab.nerc.ac.uk/standard_name/"


class GeoReferenceInfo(BaseModel):
    """GeoReference object"""

    proj: str
    crsid: str | None = None
    crstype: str
    axes: list[str]


GeoReferenceInfos = List[GeoReferenceInfo]


georeferenceinfos: GeoReferenceInfos = [
    GeoReferenceInfo(
        proj="+proj=longlat +ellps=WGS84 +datum=WGS84 +no_defs",
        crsid="http://www.opengis.net/def/crs/EPSG/0/4326",
        crstype="GeographicCRS",
        axes=["y", "x"],
    ),
    GeoReferenceInfo(
        proj=(
            "+proj=sterea +lat_0=52.15616055555555 +lon_0=5.38763888888889 +k=0.9999079"
            " +x_0=155000 +y_0=463000 +ellps=bessel"
            " +towgs84=565.4171,50.3319,465.5524,-0.398957388243134,0.343987817378283,-1.87740163998045,4.0725"
            " +units=m +no_defs"
        ),
        crsid="http://www.opengis.net/def/crs/EPSG/0/28992",
        crstype="ProjectedCRS",
        axes=["x", "y"],
    ),
    GeoReferenceInfo(
        proj=(
            "+proj=sterea +lat_0=52.15616055555555 +lon_0=5.38763888888889"
            " +k=0.9999079 +x_0=155000 +y_0=463000 +ellps=bessel +units=m +no_defs"
        ),
        crsid="http://www.opengis.net/def/crs/EPSG/0/28992",
        crstype="ProjectedCRS",
        axes=["x", "y"],
    ),
]


def get_proj_info_from_proj_string(projstring: str) -> GeoReferenceInfo:
    """Find the GeoReferenceInfo based on a proj4 string

    Args:
        projstring (str): _description_

    Returns:
        GeoReferenceInfo: _description_
    """
    for georeferenceinfo in georeferenceinfos:
        if georeferenceinfo.proj == projstring:
            return georeferenceinfo
    crs = get_crs(projstring)
    epsg = get_epsg(projstring)
    if crs is None or epsg == 4326:
        return georeferenceinfos[0]
    # Other projections, like the rotated pole grid of crs=native: with the EPSG id when there is one. Without one the id is
    # left out, as CoverageJSON prescribes for an undefined CRS. The WKT is in the crs_details of the collection.
    return GeoReferenceInfo(
        proj=projstring,
        crsid=f"http://www.opengis.net/def/crs/EPSG/0/{epsg}" if epsg is not None else None,
        crstype="GeographicCRS" if crs.is_geographic else "ProjectedCRS",
        axes=get_epsg_axis_order(epsg),
    )


@lru_cache(maxsize=64)
def get_epsg_axis_order(epsg: int | None) -> list[str]:
    """The axis order of an EPSG CRS, like ["y", "x"] for geographic CRSs with latitude first. ["x", "y"] without EPSG code."""
    if epsg is not None:
        try:
            axis_info = CRS.from_epsg(epsg).axis_info
            if axis_info and axis_info[0].direction in ("north", "south"):
                return ["y", "x"]
        except CRSError:
            pass
    return ["x", "y"]


def netcdf_coordinate_axis(ncvar: netCDF4.Variable, dimname: str) -> ValuesAxis[AwareDatetime] | ValuesAxis[str] | ValuesAxis[float]:
    """Convert a NetCDF coordinate variable to a CoverageJSON axis."""
    if dimname == "time":
        # num2date does not accept None for optional arguments such as calendar.
        date_options = {
            key: value
            for key, value in {
                "times": ncvar[:],
                "units": ncvar.units,
                "only_use_cftime_datetimes": False,
                "only_use_python_datetimes": True,
                "calendar": getattr(ncvar, "calendar", None),
            }.items()
            if value is not None
        }
        values = netCDF4.num2date(**date_options)
        # NetCDF dates are UTC but timezone-naive; CoverageJSON needs aware dates.
        return ValuesAxis[AwareDatetime](values=[value.replace(tzinfo=timezone.utc) for value in values.tolist()])

    if "str" in str(ncvar.dtype):
        return ValuesAxis[str](values=[str(value) for value in ncvar[:]])

    # Coordinates are written like the values, with the digits they have: -13.35, not -13.350000000000001
    return ValuesAxis[float](values=orjson.loads(orjson.dumps(coverage_values(ncvar[:]), option=orjson.OPT_SERIALIZE_NUMPY)))


def netcdf_coverage_referencing(
    dataset: netCDF4.Dataset, has_time: bool = True, vertical_name: str | None = None
) -> list[ReferenceSystemConnectionObject]:
    """Build spatial and temporal references, defaulting to latitude/longitude, and a vertical one for a z axis."""
    info = georeferenceinfos[0]
    if "crs" in dataset.variables:
        info = get_proj_info_from_proj_string(dataset.variables["crs"].proj4_params)
    referencing = [
        ReferenceSystemConnectionObject(
            system=ReferenceSystem(type=info.crstype, id=info.crsid),
            coordinates=info.axes,
        ),
        ReferenceSystemConnectionObject(
            system=ReferenceSystem(type="TemporalRS", calendar="Gregorian"),
            coordinates=["t"],
        ),
    ]
    if not has_time:
        referencing.pop()
    if vertical_name is not None:
        # There is no id for the vertical reference system: it is described by the name of the vertical dimension
        system = ReferenceSystem(type="VerticalCRS", description={"en": vertical_name})
        referencing.append(ReferenceSystemConnectionObject(system=system, coordinates=["z"]))
    return referencing


# 64 bit floats are written with 12 significant digits, without the noise of how they are stored, like 3.8000000000000003
# for 38 * 0.1. Whole numbers below 10^15, like a time in milliseconds, are exact and written as they are.
FLOAT64_SIGNIFICANT_DIGITS = 12
FLOAT64_EXACT_WHOLE_NUMBERS_BELOW = 1e15
# The powers of ten that a 64 bit float holds exactly. Values are rounded in blocks, which keeps the arrays small.
EXACT_POWERS_OF_TEN = np.array([float(f"1e{power}") for power in range(23)])
ROUNDING_BLOCK_SIZE = 1 << 15


def round_to_data_precision(values: np.ndarray) -> np.ndarray:
    """A flat array as 64 bit floats rounded to FLOAT64_SIGNIFICANT_DIGITS: scaled by an exact power of ten to a whole number and back"""
    rounded = np.empty(values.size, dtype=np.float64)
    largest = len(EXACT_POWERS_OF_TEN) - 1
    with np.errstate(divide="ignore", invalid="ignore", over="ignore"):
        for start in range(0, values.size, ROUNDING_BLOCK_SIZE):
            block = values[start : start + ROUNDING_BLOCK_SIZE].astype(np.float64)
            power = FLOAT64_SIGNIFICANT_DIGITS - 1 - np.floor(np.log10(np.abs(block)))
            keep = ~np.isfinite(power) | ((np.abs(block) < FLOAT64_EXACT_WHOLE_NUMBERS_BELOW) & (block == np.floor(block)))
            scale = EXACT_POWERS_OF_TEN[np.clip(np.abs(np.where(keep, 0, power)), 0, largest).astype(np.intp)]
            # 3.8000000000000003 * 10^11 = 380000000000, / 10^11 = 3.8; the other way for values of 10^12 and more
            result = np.where(power >= 0, np.rint(block * scale) / scale, np.rint(block / scale) * scale)
            inexact = ~keep & (np.abs(power) > largest)
            if inexact.any():
                # The few values that need a power of ten that is not exact, like 1e-12, are rounded as text
                result[inexact] = [float(f"{value:.{FLOAT64_SIGNIFICANT_DIGITS - 1}e}") for value in block[inexact].tolist()]
            rounded[start : start + ROUNDING_BLOCK_SIZE] = np.where(keep, block, result)
    return rounded


def coverage_axis_order(axisnames: list[str]) -> list[int]:
    """The indices of the axes in the order t, z, other axes, y, x, as CoverageJSON recommends: x is always last"""
    positions = {"t": 0, "z": 1, "y": 3, "x": 4}
    return sorted(range(len(axisnames)), key=lambda axis: positions.get(axisnames[axis], 2))


def coverage_values(values: ArrayLike) -> np.ndarray:
    """
    Flatten in C order, for orjson to write from the array, without making a Python number of each value. It writes NaN
    as null, so masked values are NaN, and a 32 bit float with the fewest digits that give the same float, like 3.8.
    """
    flat = ma.asarray(values).ravel(order="C")
    if flat.dtype.kind != "f" or flat.dtype.itemsize != 4:
        flat = ma.array(round_to_data_precision(flat.data), mask=ma.getmask(flat))
    # orjson needs a contiguous array in the byte order of this computer
    return np.ascontiguousarray(flat.filled(np.nan), dtype=flat.dtype.newbyteorder("="))


class CubeCoverage(NamedTuple):
    """A coverage with one range, and next to it the values of that range as an array (see coverage_values)"""

    coverage: Coverage
    range_name: str
    values: np.ndarray


def netcdf_to_covjson(
    metadata: dict[str, Any],
    netcdfdataset: netCDF4.Dataset,
    translate_names: dict[str, str],
    translate_dims: dict[str, str],
    requested_parameter: str | None = None,
) -> list[CubeCoverage]:
    """Converts a netcdf dataset to a CoverageJson object

    requested_parameter: the EDR parameter (layer) that the NetCDF was requested for, which names the range and the
    parameter. A layer with more than one variable gives a coverage for each, named "<parameter>.<variable>".

    Returns:
        list[CubeCoverage]: CoverageJSON objects for the variables and custom-dimension values
    """

    # float ta(time, height, y, x) ;
    netcdfdimname_to_covdimname = {"x": "x", "y": "y", "time": "t"}
    netcdfdimname_to_covdimname.update(translate_dims)
    netcdfdimname_to_covdimname["time"] = "t"

    # Loop through the grid variables in the NetCDF file
    coverages = []
    grid_variables = [name for name in netcdfdataset.variables if "grid_mapping" in netcdfdataset.variables[name].ncattrs()]

    for variablename in grid_variables:
        variable = netcdfdataset.variables[variablename]
        layer_name = range_name = requested_parameter or translate_names.get(variablename, variablename)
        if requested_parameter and len(grid_variables) > 1:
            range_name = f"{requested_parameter}.{variablename}"

        layer_metadata = metadata[layer_name]
        layer_dimensions = layer_metadata.get("dims") or {}
        dimensions_by_cdf_name = {dim["cdfName"]: dim for dim in layer_dimensions.values()}

        # Get the names of the variable
        axes: dict[str, ValuesAxis[AwareDatetime] | ValuesAxis[str] | ValuesAxis[float]] = {}
        vertical_name = None
        axisnames = []
        shape = []
        custom_dim_values = []
        custom_dim_name = None
        custom_dim_axis = None
        for dim_index, dimname in enumerate(variable.dimensions):
            dimension_metadata = dimensions_by_cdf_name.get(dimname, {})
            is_spatial_or_time = dimname in ("x", "y", "time")
            if not is_spatial_or_time and dimension_metadata.get("hidden", False):
                continue

            ncvar = netcdfdataset.variables[dimname]
            is_vertical = not is_spatial_or_time and dimension_metadata["type"] == "dimtype_vertical"
            if ncvar.size >= 1 and not is_spatial_or_time and not is_vertical:
                custom_dim_name = netcdfdimname_to_covdimname.get(dimname, dimname)
                custom_dim_axis = dim_index
                custom_dim_values = ncvar[:].tolist()
                continue

            if is_vertical:
                vertical_name = dimension_metadata.get("serviceName", dimname)
            coverage_axis_name = "z" if is_vertical else netcdfdimname_to_covdimname.get(dimname, dimname)
            axisnames.append(coverage_axis_name)
            # Fill in the shape object for the NdArray
            shape.append(ncvar.size)

            axes[coverage_axis_name] = netcdf_coordinate_axis(ncvar, dimname)

        referencing = netcdf_coverage_referencing(netcdfdataset, has_time="t" in axes, vertical_name=vertical_name)

        # The axes of the range in the order t, z, y, x, with x always last, whatever the order of the dimensions in the NetCDF
        axis_order = coverage_axis_order(axisnames)
        netcdf_shape = shape
        axisnames = [axisnames[axis] for axis in axis_order]
        shape = [shape[axis] for axis in axis_order]

        unit_of_measurement = getattr(variable, "units", "") or "unknown"
        unit = Unit(symbol=Symbol(value=unit_of_measurement, type=SYMBOL_TYPE_URL))
        parameter_name = getattr(variable, "long_name", getattr(variable, "standard_name", variablename))

        if len(custom_dim_values) == 0:
            # Add the parameter
            layer = layer_metadata["layer"]
            # The metadata of this variable; a layer with more variables, like wind components, has one for each
            layer_variables = layer.get("variables") or [{}]
            parameter_metadata = next((item for item in layer_variables if item.get("variableName") == variablename), layer_variables[0])
            if "label" in layer:
                parameter_name = parameter_metadata["label"]
                parameter_standard_name = parameter_metadata["standard_name"]
            elif "long_name" in variable.ncattrs():
                parameter_standard_name = parameter_metadata.get("standard_name", getattr(variable, "long_name"))
            elif "standard_name" in variable.ncattrs():
                parameter_standard_name = getattr(variable, "standard_name")
            else:
                parameter_standard_name = variablename
            if len(grid_variables) > 1 and "standard_name" in variable.ncattrs():
                # A variable of a layer with more variables, like a wind component: its own standard name
                parameter_standard_name = getattr(variable, "standard_name")

            parameter = Parameter(
                # TODO: KDP-1622 Fix the difference in the ObservedProperty between DescribeCoverage from the
                #  Adaguc Config and the NetCDF values
                id=parameter_name,
                observedProperty=ObservedProperty(
                    id=f"{VOCAB_ENDPOINT_URL}{parameter_standard_name}",
                    label={"en": parameter_name},
                ),
                description={"en": parameter_name},
                unit=unit,
            )
        else:
            parameter = Parameter(
                # TODO: KDP-1622 Fix the difference in the ObservedProperty between DescribeCoverage from the
                #  Adaguc Config and the NetCDF values
                observedProperty=ObservedProperty(label={"en": parameter_name}),
                description={"en": parameter_name},
                unit=unit,
            )

        variable_values = variable[:]
        selection: list[slice | int] = [slice(None)] * variable.ndim
        for index, custom_dim_value in enumerate(custom_dim_values or [None]):
            values = variable_values
            custom = {}
            if custom_dim_axis is not None:
                # A member doesn't have to be the outermost dimension (for example, time, member, y, x).
                # Select the custom dim value before flattening the other axes.
                selection[custom_dim_axis] = index
                values = variable_values[tuple(selection)]
                custom = {f"custom:{custom_dim_name}": custom_dim_value}

            # Without the hidden dimensions and the custom dimension, which have one value here
            values = ma.asarray(values).reshape(netcdf_shape).transpose(axis_order)
            array = coverage_values(values)
            if array.size != np.prod(shape):
                raise ValueError(f"A range of {array.size} values does not have the shape {shape}")
            # The range and the coverage are made without validation, which needs the values: they are next to the coverage
            ranges = {range_name: NdArrayFloat.model_construct(axisNames=axisnames, shape=shape, values=[])}
            domain = Domain(domainType=DomainType.grid, axes=axes, referencing=referencing, **custom)
            coverage = Coverage.model_construct(domain=domain, ranges=ranges, parameters={range_name: parameter})
            coverages.append(CubeCoverage(coverage, range_name, array))

    return coverages


def cube_coverages_json(cube_coverages: list[CubeCoverage]) -> bytes:
    """The CoverageJSON text of one coverage, or of a CoverageCollection of more: orjson writes the values from their arrays"""
    if len(cube_coverages) == 1:
        document = cube_coverages[0].coverage.model_dump(mode="json", exclude_none=True, by_alias=True)
        coverage_documents = [document]
    else:
        parameters: dict[str, Parameter] = {}
        for cube_coverage in cube_coverages:
            parameters = parameters | cube_coverage.coverage.parameters
        collection = CoverageCollection.model_construct(
            coverages=[cube_coverage.coverage for cube_coverage in cube_coverages], parameters=parameters
        )
        document = collection.model_dump(mode="json", exclude_none=True, by_alias=True)
        coverage_documents = document["coverages"]
    for coverage_document, cube_coverage in zip(coverage_documents, cube_coverages):
        coverage_document["ranges"][cube_coverage.range_name]["values"] = cube_coverage.values
    return orjson.dumps(document, option=orjson.OPT_SERIALIZE_NUMPY)
