"""
Convert a netcdf dataset to coverage json
"""

from __future__ import annotations
import logging
import math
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
    return ValuesAxis[float](values=round_to_data_precision(ncvar[:].data).tolist())


def netcdf_coverage_referencing(
    dataset: netCDF4.Dataset, has_time: bool = True, vertical_name: str | None = None
) -> list[ReferenceSystemConnectionObject]:
    """
    Build the references of the axes of a coverage: x and y (defaulting to latitude/longitude), t when it has a time axis,
    and z when it has a vertical axis. CoverageJSON requires a reference system for each of these axes. The vertical
    reference system is described by the name of the vertical dimension, as there is no id for it.
    """
    info = georeferenceinfos[0]
    if "crs" in dataset.variables:
        info = get_proj_info_from_proj_string(dataset.variables["crs"].proj4_params)
    referencing = [
        ReferenceSystemConnectionObject(
            system=ReferenceSystem(type=info.crstype, id=info.crsid),
            coordinates=info.axes,
        )
    ]
    if has_time:
        referencing.append(
            ReferenceSystemConnectionObject(system=ReferenceSystem(type="TemporalRS", calendar="Gregorian"), coordinates=["t"])
        )
    if vertical_name is not None:
        referencing.append(
            ReferenceSystemConnectionObject(
                system=ReferenceSystem(type="VerticalCRS", description={"en": vertical_name}), coordinates=["z"]
            )
        )
    return referencing


# Significant digits that values are written with. A 32 bit float is told apart from every other by 9 digits, and
# often by 7 or 8. 12 digits are far more than packed data and measurements have; a 64 bit float can hold 15 to 17.
FLOAT32_SIGNIFICANT_DIGITS = (7, 8, 9)
FLOAT64_SIGNIFICANT_DIGITS = 12
# Whole numbers below this are written as they are: they are exact, and a count, an identifier or a time in milliseconds
# can have more than 12 digits. Noise of a calculation cannot turn one whole number of this size into another.
FLOAT64_EXACT_WHOLE_NUMBERS_BELOW = 1e15


# The powers of ten that a 64 bit float holds exactly: 10^0 to 10^22. They are written out and not calculated: 10^23 is
# not exact, and numpy calculates it as 1e23 or as 1.0000000000000001e23, depending on the processor it runs on.
EXACT_POWERS_OF_TEN = np.array([float(f"1e{power}") for power in range(23)])


def round_significant(values: np.ndarray, digits: int) -> np.ndarray:
    """
    64 bit floats rounded to `digits` significant digits: scaled by a power of ten to a whole number and back. The whole
    number and the power of ten are exact, and dividing or multiplying two exact numbers gives the 64 bit float nearest
    to the decimal, which is written as that decimal. This needs a power of ten that is exact, so of at most 10^22
    (see EXACT_POWERS_OF_TEN); the few values that need a larger one, like 1e-12 for 12 digits, are rounded as text.
    Zero, infinite and NaN are returned as they are.
    """
    rounded = values.copy()
    with np.errstate(divide="ignore", invalid="ignore"):
        power = digits - 1 - np.floor(np.log10(np.abs(values)))
    finite = np.isfinite(power)
    largest = len(EXACT_POWERS_OF_TEN) - 1

    # Up to a whole number and back: 3.8000000000000003 * 10^11 = 380000000000, / 10^11 = 3.8
    multiply = finite & (power >= 0) & (power <= largest)
    scale = EXACT_POWERS_OF_TEN[power[multiply].astype(np.intp)]
    rounded[multiply] = np.round(values[multiply] * scale) / scale

    # Values with more than `digits` digits before the decimal point, down to a whole number and back
    divide = finite & (power < 0) & (power >= -largest)
    scale = EXACT_POWERS_OF_TEN[(-power[divide]).astype(np.intp)]
    rounded[divide] = np.round(values[divide] / scale) * scale

    # Too small or too large for an exact power of ten
    other = finite & (np.abs(power) > largest)
    if np.any(other):
        rounded[other] = [float(f"{value:.{digits - 1}e}") for value in values[other].tolist()]
    return rounded


# Values are rounded in blocks of this size: the arrays that the rounding of a block needs then fit in the cache of the
# processor, which makes rounding millions of values more than twice as fast as with arrays of all values at once.
ROUNDING_BLOCK_SIZE = 1 << 15


def round_block(doubles: np.ndarray, digits: tuple[int, ...], same_as: np.ndarray | None) -> np.ndarray | None:
    """
    A block of 64 bit floats rounded to significant digits, like round_significant, but with the work that all `digits`
    share done once and without making selections of the values. With more than one number of digits, every value gets
    the first number of digits with which it is still the same 32 bit float as in `same_as`.

    Returns None for a block with values that need a power of ten that is not exact (see round_significant): those are
    rare, and are left to the slower rounding of round_to_data_precision_per_value.
    """
    special = ~np.isfinite(doubles)
    magnitude = np.abs(doubles)
    # Zero has no decimal exponent, and stays zero with any: give it, and NaN and infinite, the exponent of 1
    without_exponent = special | (magnitude == 0)
    if without_exponent.any():
        magnitude[without_exponent] = 1.0
    exponent = np.floor(np.log10(magnitude)).astype(np.intp)
    largest = len(EXACT_POWERS_OF_TEN) - 1

    rounded = None
    more_digits = None  # the values that are not the same 32 bit float yet
    for number_of_digits in digits:
        power = number_of_digits - 1 - exponent
        lowest, highest = int(power.min()), int(power.max())
        if lowest < -largest or highest > largest:
            return None
        if lowest >= 0:
            # Up to a whole number and back: 3.8000000000000003 * 10^11 = 380000000000, / 10^11 = 3.8
            scale = EXACT_POWERS_OF_TEN[power]
            candidates = np.multiply(doubles, scale)
            np.rint(candidates, out=candidates)
            np.divide(candidates, scale, out=candidates)
        elif highest < 0:
            # Values with more than `digits` digits before the decimal point, down to a whole number and back
            scale = EXACT_POWERS_OF_TEN[-power]
            candidates = np.divide(doubles, scale)
            np.rint(candidates, out=candidates)
            np.multiply(candidates, scale, out=candidates)
        else:
            scale = EXACT_POWERS_OF_TEN[np.abs(power)]
            candidates = np.where(power >= 0, np.rint(doubles * scale) / scale, np.rint(doubles / scale) * scale)
        if rounded is None:
            rounded = candidates
        else:
            np.copyto(rounded, candidates, where=more_digits)
        if same_as is None:
            break
        differs = candidates.astype(np.float32) != same_as
        more_digits = differs if more_digits is None else more_digits & differs
        if without_exponent.any():
            more_digits &= ~special
        if not more_digits.any():
            break
    if special.any():
        # NaN and infinite are returned as they are
        np.copyto(rounded, doubles, where=special)
    return rounded


def round_to_data_precision(values: np.ndarray) -> np.ndarray:
    """
    Values as 64 bit floats that are written in JSON with as many digits as the data has, instead of with the noise of
    how they are stored:
    - A 32 bit float written as it is gives 17 digits, like -21.036102294921875 or 3.799999952316284. It is rounded to
      the fewest of 7, 8 or 9 significant digits that still give the same 32 bit float: -21.036102 and 3.8.
    - Packed data unpacked to 64 bit, like 38 * 0.1 = 3.8000000000000003: rounded to 12 significant digits (3.8).
    This makes the JSON about half as long, and about a fifth smaller after compression.

    For 32 bit floats nothing is lost: the value written gives the same 32 bit float. A 64 bit float changes by at most
    5 parts in 10^12, far less than the precision of packed data or of a measurement; a 64 bit value that really has more
    than 12 significant digits loses the digits after the 12th. Whole numbers below 10^15 are not rounded, see
    FLOAT64_EXACT_WHOLE_NUMBERS_BELOW.

    Integers are returned as they are. Values that are not finite are left for the caller.
    """
    if not np.issubdtype(values.dtype, np.floating):
        return values
    is_float32 = values.dtype.itemsize <= 4
    flat = np.ascontiguousarray(values).reshape(-1)
    rounded = np.empty(flat.size, dtype=np.float64)
    with np.errstate(divide="ignore", invalid="ignore", over="ignore"):
        for start in range(0, flat.size, ROUNDING_BLOCK_SIZE):
            block = flat[start : start + ROUNDING_BLOCK_SIZE]
            doubles = block.astype(np.float64)
            if is_float32:
                result = round_block(doubles, FLOAT32_SIGNIFICANT_DIGITS, block)
            else:
                result = round_block(doubles, (FLOAT64_SIGNIFICANT_DIGITS,), None)
                if result is not None:
                    # Whole numbers are exact, and are not rounded
                    whole = (np.abs(doubles) < FLOAT64_EXACT_WHOLE_NUMBERS_BELOW) & (doubles == np.floor(doubles))
                    np.copyto(result, doubles, where=whole)
            rounded[start : start + ROUNDING_BLOCK_SIZE] = round_to_data_precision_per_value(block) if result is None else result
    return rounded.reshape(values.shape)


def round_to_data_precision_per_value(values: np.ndarray) -> np.ndarray:
    """
    round_to_data_precision for any floating point values, also those that need a power of ten that is not exact. It makes
    a selection of the values for every step, which is slower. round_to_data_precision gives the same values.
    """
    if not np.issubdtype(values.dtype, np.floating):
        return values
    doubles = values.astype(np.float64)
    if values.dtype.itemsize > 4:
        rounded = round_significant(doubles, FLOAT64_SIGNIFICANT_DIGITS)
        with np.errstate(invalid="ignore"):
            whole = (np.abs(doubles) < FLOAT64_EXACT_WHOLE_NUMBERS_BELOW) & (doubles == np.floor(doubles))
        rounded[whole] = doubles[whole]
        return rounded
    # 32 bit floats: more digits for the values that fewer digits do not give back
    rounded = doubles.copy()
    todo = np.arange(values.size)
    for digits in FLOAT32_SIGNIFICANT_DIGITS:
        candidates = round_significant(doubles[todo], digits)
        rounded[todo] = candidates
        todo = todo[candidates.astype(np.float32) != values[todo]]
        if todo.size == 0:
            break
    return rounded


# The order of the axes of a range: t, z, y, x, as CoverageJSON recommends. x is always the last axis and y the one before
# it; an axis with another name comes before y.
AXES_BEFORE_OTHERS = ("t", "z")
LAST_AXES = ("y", "x")


def coverage_axis_order(axisnames: list[str]) -> list[int]:
    """The indices of the axes in the order t, z, other axes, y, x: x is always last and y second to last."""

    def position(axis: int) -> int:
        name = axisnames[axis]
        if name in AXES_BEFORE_OTHERS:
            return AXES_BEFORE_OTHERS.index(name)
        if name in LAST_AXES:
            return len(AXES_BEFORE_OTHERS) + 1 + LAST_AXES.index(name)
        return len(AXES_BEFORE_OTHERS)

    return sorted(range(len(axisnames)), key=position)


def range_values(values: ArrayLike) -> np.ndarray:
    """
    The values of a range as a flat array in C order, for orjson to write: it writes an array of numbers straight to
    JSON text, without making a Python number of each. NaN and infinite values are written as null, so masked values
    are NaN in this array.

    32 bit floats stay as they are: orjson writes each with the fewest digits that give the same 32 bit float, like 3.8
    for 3.799999952316284. Other floats are rounded to the precision of the data first (see round_to_data_precision),
    and whole numbers become floats, as the range is an NdArray of floats.
    """
    flat = ma.asarray(values).ravel(order="C")
    data = flat.data
    if data.dtype == np.float32:
        array = data
    elif np.issubdtype(data.dtype, np.floating) and data.dtype.itemsize < 4:
        array = data.astype(np.float32)
    elif np.issubdtype(data.dtype, np.floating):
        array = round_to_data_precision(data)
    else:
        array = data.astype(np.float64)
    if ma.is_masked(flat):
        if array is data:
            array = array.copy()  # not the array of the caller
        array[ma.getmaskarray(flat)] = np.nan
    # orjson needs a contiguous array in the byte order of this computer
    return np.ascontiguousarray(array, dtype=array.dtype.newbyteorder("="))


def values_json(values: np.ndarray) -> bytes:
    """The JSON text of an array of range_values: a list of numbers and nulls"""
    return orjson.dumps(values, option=orjson.OPT_SERIALIZE_NUMPY)


def coverage_range(axisnames: list[str], shape: list[int], number_of_values: int) -> NdArrayFloat:
    """
    The NdArray of floats of a cube coverage, without its values: those are kept as an array next to the coverage, see
    CubeCoverage. It is made without the validation of NdArray, which needs the values; what that checks is checked here.
    """
    if len(axisnames) != len(shape) or number_of_values != math.prod(shape):
        raise ValueError(f"A range of {number_of_values} values does not have the axes {axisnames} of the shape {shape}")
    return NdArrayFloat.model_construct(axisNames=axisnames, shape=shape, values=[])


class CubeCoverage(NamedTuple):
    """
    A coverage of a cube, with one range. The values of that range are not in the coverage: they are this array (see
    range_values), which cube_coverages_json writes to JSON without making a list of Python numbers of it.
    """

    coverage: Coverage
    range_name: str
    values: np.ndarray

    def with_values(self) -> Coverage:
        """The coverage with the values in its range as a list, None for missing values: the numbers that the JSON has"""
        array = self.coverage.ranges[self.range_name].model_copy(update={"values": orjson.loads(values_json(self.values))})
        return self.coverage.model_copy(update={"ranges": {self.range_name: array}})


def netcdf_to_covjson(
    metadata: dict[str, Any],
    netcdfdataset: netCDF4.Dataset,
    translate_names: dict[str, str],
    translate_dims: dict[str, str],
    requested_parameter: str | None = None,
) -> list[Coverage]:
    """
    Converts a netcdf dataset to CoverageJSON objects, see netcdf_to_cube_coverages. The values of the ranges are lists
    in these objects, which takes time and memory for a large cube: cube_responses_to_covjson does not make them.
    """
    cube_coverages = netcdf_to_cube_coverages(metadata, netcdfdataset, translate_names, translate_dims, requested_parameter)
    return [cube_coverage.with_values() for cube_coverage in cube_coverages]


def netcdf_to_cube_coverages(
    metadata: dict[str, Any],
    netcdfdataset: netCDF4.Dataset,
    translate_names: dict[str, str],
    translate_dims: dict[str, str],
    requested_parameter: str | dict[str, str] | None = None,
) -> list[CubeCoverage]:
    """Converts a netcdf dataset to the coverages of a cube, each with the values of its range as an array

    requested_parameter: the EDR parameter (layer) that the NetCDF was requested for. Its name is the name of the range
    and of the parameter in the coverage. A layer with more than one variable, like wind components, gives a coverage for
    each variable, named "<parameter>.<variable>" as in position queries. Without requested_parameter the name of the
    layer is looked up in translate_names by the name of the variable, which cannot tell apart layers that share a
    variable.

    A NetCDF that was requested for more than one parameter, each of a layer with one variable, takes a dict as
    requested_parameter: the parameter of each of its variables, by the name of the variable. The coverages are in the
    order of that dict.

    Returns:
        list[CubeCoverage]: a coverage for every variable and custom-dimension value
    """

    # float ta(time, height, y, x) ;
    netcdfdimname_to_covdimname = {"x": "x", "y": "y", "time": "t"}
    netcdfdimname_to_covdimname.update(translate_dims)
    netcdfdimname_to_covdimname["time"] = "t"

    # The grid variables of the NetCDF file; the others are coordinates and the like
    grid_variables = [name for name in netcdfdataset.variables if "grid_mapping" in netcdfdataset.variables[name].ncattrs()]

    # The number of variables of the layer of a variable: all grid variables of the file, or one for each parameter
    variables_of_layer = len(grid_variables)
    if isinstance(requested_parameter, dict):
        variables_of_layer = 1
        grid_variables = [name for name in requested_parameter if name in grid_variables]

    coverages = []
    for variablename in grid_variables:
        variable = netcdfdataset.variables[variablename]
        if requested_parameter is None:
            layer_name = range_name = translate_names.get(variablename, variablename)
        elif isinstance(requested_parameter, dict):
            layer_name = range_name = requested_parameter[variablename]
        else:
            layer_name = requested_parameter
            range_name = requested_parameter if variables_of_layer == 1 else f"{requested_parameter}.{variablename}"

        layer_metadata = metadata[layer_name]
        layer_dimensions = layer_metadata.get("dims") or {}
        dimensions_by_cdf_name = {dim["cdfName"]: dim for dim in layer_dimensions.values()}

        # The axes of this variable
        axes: dict[str, ValuesAxis[AwareDatetime] | ValuesAxis[str] | ValuesAxis[float]] = {}
        axisnames = []
        shape = []
        custom_dim_values = []
        custom_dim_name = None
        custom_dim_axis = None
        vertical_name = None
        for dim_index, dimname in enumerate(variable.dimensions):
            dimension_metadata = dimensions_by_cdf_name.get(dimname, {})
            is_spatial_or_time = dimname in ("x", "y", "time")
            if not is_spatial_or_time and dimension_metadata.get("hidden", False):
                continue

            ncvar = netcdfdataset.variables[dimname]
            is_vertical = not is_spatial_or_time and dimension_metadata.get("type") == "dimtype_vertical"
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
        reorder = axis_order != list(range(len(axisnames)))
        netcdf_shape = shape
        axisnames = [axisnames[axis] for axis in axis_order]
        shape = [shape[axis] for axis in axis_order]

        # The NetCDF has the units of the values: those of the layer configuration, also after a unit conversion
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
            if variables_of_layer > 1 and "standard_name" in variable.ncattrs():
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

            if reorder:
                # Without the hidden dimensions and the custom dimension, which have one value here
                values = ma.asarray(values).reshape(netcdf_shape).transpose(axis_order)
            array = range_values(values)
            ranges = {range_name: coverage_range(axisnames, shape, array.size)}
            domain = Domain(domainType=DomainType.grid, axes=axes, referencing=referencing, **custom)
            # The domain, the parameter and the range are valid: the coverage is made of them as they are. Validating it
            # would validate the range again, which has its values next to the coverage.
            coverage = Coverage.model_construct(domain=domain, ranges=ranges, parameters={range_name: parameter})
            coverages.append(CubeCoverage(coverage, range_name, array))

    return coverages


class CubeParameterError(Exception):
    """The NetCDF of a parameter could not be read, for example because adaguc-server answered with an error message"""


def variable_of_parameter(metadata: dict[str, Any], parameter_name: str) -> str | None:
    """The name of the variable of a parameter (layer) that has one variable; None for a layer with more or without"""
    variables = (metadata.get(parameter_name, {}).get("layer") or {}).get("variables") or []
    if len(variables) != 1:
        return None
    return variables[0].get("variableName")


def cube_responses_to_covjson(
    responses: list[tuple[str | list[str], bytes]],
    metadata: dict[str, Any],
    translate_names: dict[str, str],
    translate_dims: dict[str, str],
    parameter_order: list[str] | None = None,
) -> bytes | None:
    """
    The CoverageJSON, serialized, of the NetCDF files that adaguc-server returned for the parameters of a cube request:
    one Coverage, or a CoverageCollection. None when there is no coverage.

    Each response is the name of a parameter with its NetCDF, or a list of the names of the parameters that are
    together in one NetCDF (see get_coverages in routers/edr_cube.py). The coverages are in the order of parameter_order,
    the order in which the parameters were asked for; without it, in the order of the responses.

    Runs in a separate process (see routers/edr_cube.py): for a large cube, like millions of values, converting and
    serializing takes Python work that holds the GIL, which would hold up all other requests of the server.

    Raises:
        CubeParameterError: with the parameter name, when its NetCDF cannot be read
    """
    coverages_of_parameter: dict[str, list[CubeCoverage]] = {}
    for parameters, netcdf in responses:
        parameter_names = [parameters] if isinstance(parameters, str) else list(parameters)
        try:
            with netCDF4.Dataset(f"{parameter_names[0]}.nc", memory=netcdf) as dataset:
                if len(parameter_names) == 1:
                    coverages = netcdf_to_cube_coverages(metadata, dataset, translate_names, translate_dims, parameter_names[0])
                    coverages_of_parameter.setdefault(parameter_names[0], []).extend(coverages)
                else:
                    parameter_of_variable = {variable_of_parameter(metadata, name): name for name in parameter_names}
                    for coverage in netcdf_to_cube_coverages(metadata, dataset, translate_names, translate_dims, parameter_of_variable):
                        coverages_of_parameter.setdefault(coverage.range_name, []).append(coverage)
        except OSError as exc:
            raise CubeParameterError(",".join(parameter_names)) from exc
    order = [name for name in (parameter_order or []) if name in coverages_of_parameter]
    order += [name for name in coverages_of_parameter if name not in order]
    cube_coverages = [coverage for name in order for coverage in coverages_of_parameter[name]]
    if not cube_coverages:
        return None
    return cube_coverages_json(cube_coverages)


def cube_coverages_json(cube_coverages: list[CubeCoverage]) -> bytes:
    """
    The CoverageJSON text of one coverage, or of a CoverageCollection of more than one. The values of the ranges are
    nearly all of a large cube: orjson writes them from their arrays, see range_values. The rest of the text is what
    the models of covjson_pydantic give.
    """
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
