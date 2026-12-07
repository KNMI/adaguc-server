"""
EDR on tiled satellite imagery: a layer with TileSettings must give the same answers as the same layer without tiles.

The tests run on three time steps of a geostationary grid of 200 x 200 cells, in which every cell holds
time step * 1000000 + row * 1000 + column, so a returned value tells exactly which cell of which file it came from. See
data/datasets/tiled_geos/create_tiled_geos.py. The layer is tiled in tiles of 50 x 50 cells, with at most 2 tiles in
one image: 16 tiles at level 1 (the cells of the source grid), 4 at level 2 (cells of 2 x 2) and 1 at level 3 (4 x 4).
"""

import os

import numpy as np
import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from fastapi.testclient import TestClient
from pyproj import CRS, Transformer

from main import app

TILED = "/edr/collections/adaguc.tests.tiled_geos.tiled"
UNTILED = "/edr/collections/adaguc.tests.tiled_geos.untiled"
PARAMETER = {TILED: "cell", UNTILED: "cell_untiled"}
TIMES = ["2026-01-01T12:00:00Z", "2026-01-01T12:10:00Z", "2026-01-01T12:20:00Z"]
ALL_TIMES = f"{TIMES[0]}/{TIMES[-1]}"
GRID = {"left": -0.0084, "top": 0.1222, "cellsize": 8.4e-05, "columns": 200, "rows": 200}
# The projection of the files has a satellite height of 1, so that its coordinates are angles. This is the same projection in metres.
SATELLITE_HEIGHT = 35785863.0
GEOS_TO_LONLAT = Transformer.from_crs(
    CRS.from_proj4(f"+proj=geos +h={SATELLITE_HEIGHT} +a=6378137 +b=6356752.3 +lon_0=0 +sweep=y"), "EPSG:4326", always_xy=True
)


@pytest.fixture(scope="module", autouse=True)
def ingest_data():
    os.environ["ADAGUC_CONFIG"] = os.path.join(os.environ["ADAGUC_PATH"], "data", "config", "adaguc.dataset.xml")
    AdagucTestTools().cleanTempDir()
    AdagucTestTools().cleanPostgres()
    status, _, _ = AdagucTestTools().runADAGUCServer(
        args=["--updatedb", "--config", os.environ["ADAGUC_CONFIG"] + ",adaguc.tests.tiled_geos.xml"],
        isCGI=False,
        showLogOnError=False,
        showLog=False,
    )
    assert status == 0
    tiles = [name for name in os.listdir(os.path.join(os.environ["ADAGUC_TMP"], "tiled_geos")) if name.endswith("tile.nc")]
    assert len(tiles) == len(TIMES) * (16 + 4 + 1)


@pytest.fixture(name="client")
def fixture_client():
    yield TestClient(app)


def cell_centre(row: int, column: int) -> tuple[float, float]:
    """The x and y of the centre of a cell in the projection of the grid, in radians"""
    return GRID["left"] + (column + 0.5) * GRID["cellsize"], GRID["top"] - (row + 0.5) * GRID["cellsize"]


def cell_centre_lonlat(row: int, column: int) -> tuple[float, float]:
    x, y = cell_centre(row, column)
    return GEOS_TO_LONLAT.transform(x * SATELLITE_HEIGHT, y * SATELLITE_HEIGHT)


def native_bbox(first_row: int, last_row: int, first_column: int, last_column: int) -> str:
    """A bbox in the projection of the grid which covers these cells, from centre to centre"""
    left, top = cell_centre(first_row, first_column)
    right, bottom = cell_centre(last_row, last_column)
    return f"{left},{bottom},{right},{top}"


def get_cube(client: TestClient, collection: str, query: str):
    """The x, y and t values of a cube response, and its values as time steps by rows of y by columns of x (None is nan)"""
    parameter = PARAMETER[collection]
    resp = client.get(f"{collection}/cube?parameter-name={parameter}&{query}")
    assert resp.status_code == 200, resp.text
    coverage = resp.json()
    axes = coverage["domain"]["axes"]
    x, y, t = axes["x"]["values"], axes["y"]["values"], axes["t"]["values"]
    assert coverage["ranges"][parameter]["axisNames"] == ["t", "y", "x"]
    values = np.array([np.nan if value is None else value for value in coverage["ranges"][parameter]["values"]], dtype=float)
    return x, y, t, values.reshape(len(t), len(y), len(x))


def get_position(client: TestClient, collection: str, lon: float, lat: float, datetime: str) -> list:
    parameter = PARAMETER[collection]
    resp = client.get(f"{collection}/position?parameter-name={parameter}&coords=POINT({lon} {lat})&datetime={datetime}")
    assert resp.status_code == 200, resp.text
    return resp.json()["ranges"][parameter]["values"]


def source_cells(x: list, y: list) -> tuple[np.ndarray, np.ndarray]:
    """The row and column of the source cell at each position of a grid in the projection of the source grid"""
    columns = np.floor((np.array(x) - GRID["left"]) / GRID["cellsize"]).astype(int)
    rows = np.floor((GRID["top"] - np.array(y)) / GRID["cellsize"]).astype(int)
    return np.meshgrid(rows, columns, indexing="ij")


# Cells in the corners of the grid, in the middle of a tile and on both sides of the edges between tiles
POSITION_CELLS = [(0, 0), (20, 10), (49, 49), (49, 50), (50, 49), (50, 50), (75, 120), (100, 99), (199, 199)]


@pytest.mark.parametrize(("row", "column"), POSITION_CELLS)
@pytest.mark.parametrize("collection", [TILED, UNTILED])
def test_position_is_the_value_of_the_cell_at_the_location(client: TestClient, collection, row, column):
    """A position query reads the tile in which the location is. It used to read the tile at x=0, y=0 of the projection, and gave no value."""
    lon, lat = cell_centre_lonlat(row, column)
    assert get_position(client, collection, lon, lat, TIMES[1]) == [1000000 + row * 1000 + column]


@pytest.mark.parametrize("collection", [TILED, UNTILED])
def test_position_time_series_has_all_time_steps(client: TestClient, collection):
    """There are more time steps than maxtilesinimage: the time series is not cut off, each time step reads its own tile"""
    row, column = 120, 75
    lon, lat = cell_centre_lonlat(row, column)
    assert get_position(client, collection, lon, lat, ALL_TIMES) == [
        timestep * 1000000 + row * 1000 + column for timestep in range(len(TIMES))
    ]


@pytest.mark.parametrize("datetime", [TIMES[2], ALL_TIMES])
def test_cube_native_reads_the_cells_of_the_source_grid(client: TestClient, datetime):
    """
    crs=native on two tiles: every value is the value of the source cell at its position, for one and for more time
    steps. The tiling level used to depend on the number of time steps in the request.
    """
    x, y, t, values = get_cube(client, TILED, f"crs=native&bbox={native_bbox(10, 39, 30, 69)}&datetime={datetime}")
    assert (len(y), len(x)) == (30, 40)
    rows, columns = source_cells(x, y)
    for index, time in enumerate(t):
        np.testing.assert_array_equal(values[index], TIMES.index(time) * 1000000 + rows * 1000 + columns)


@pytest.mark.parametrize("datetime", [TIMES[0], ALL_TIMES])
def test_cube_default_grid_is_the_same_as_without_tiles(client: TestClient, datetime):
    """
    EPSG:4326 without a resolution: the grid has the resolution of the whole source grid, as without tiles. It used to
    have the resolution of the first tile that was read, which differs from tile to tile in another projection.
    """
    left, bottom = cell_centre_lonlat(39, 30)
    right, top = cell_centre_lonlat(10, 69)
    query = f"bbox={left},{bottom},{right},{top}&datetime={datetime}"
    x, y, t, values = get_cube(client, TILED, query)
    x_untiled, y_untiled, t_untiled, values_untiled = get_cube(client, UNTILED, query)
    assert (x, y, t) == (x_untiled, y_untiled, t_untiled)
    assert not np.isnan(values).any()
    np.testing.assert_array_equal(values, values_untiled)


def test_cube_larger_than_maxtilesinimage_has_no_holes(client: TestClient):
    """
    The whole grid at the resolution of the source grid needs 16 tiles, where 2 are allowed: it is read from the one
    tile of level 3, which has cells of 4 x 4 source cells. Every position has a value of a source cell in the same
    cell of 4 x 4. The grid used to be filled for the part of the first tiles only.
    """
    x, y, _, values = get_cube(client, TILED, f"crs=native&bbox={native_bbox(0, 199, 0, 199)}&datetime={TIMES[1]}")
    assert (len(y), len(x)) == (200, 200)
    assert not np.isnan(values).any()
    rows, columns = source_cells(x, y)
    value_rows, value_columns = (values[0] - 1000000) // 1000, (values[0] - 1000000) % 1000
    np.testing.assert_array_equal(value_rows // 4, rows // 4)
    np.testing.assert_array_equal(value_columns // 4, columns // 4)


def test_cube_larger_than_maxtilesinimage_has_the_resolution_of_its_tiles(client: TestClient):
    """EPSG:4326 without a resolution, for the whole grid: the cells are 4 times as large as without tiles, as in the tile of level 3 that is read"""
    longitudes, latitudes = zip(*[cell_centre_lonlat(row, column) for row in (0, 199) for column in (0, 199)])
    query = f"bbox={min(longitudes)},{min(latitudes)},{max(longitudes)},{max(latitudes)}&datetime={TIMES[0]}"
    x, y, _, values = get_cube(client, TILED, query)
    x_untiled, y_untiled, _, values_untiled = get_cube(client, UNTILED, query)
    assert len(x) == pytest.approx(len(x_untiled) / 4, abs=1)
    assert len(y) == pytest.approx(len(y_untiled) / 4, abs=1)
    # The same part of the grid has values, the rest of the bbox is outside the source grid
    assert np.isnan(values).mean() == pytest.approx(np.isnan(values_untiled).mean(), abs=0.02)
    assert np.isnan(values).mean() < 0.5


@pytest.mark.parametrize(
    ("query", "step"),
    [
        ("&resolution-x=100&resolution-y=100", 2),  # every 2nd cell: level 2, but its 4 tiles for the whole grid are too many, so level 3
        ("&resolution-x=50&resolution-y=50", 4),  # every 4th cell: level 3
        ("&resolution-x=20&resolution-y=20", 10),  # every 10th cell: level 3 is the coarsest there is
    ],
)
def test_cube_with_a_lower_resolution_reads_coarser_tiles(client: TestClient, query, step):
    """
    A lower resolution is read from the tiling level with cells that are not larger than the requested cells. Here that is the
    one tile of level 3: every value is the value of a source cell in the same cell of 4 x 4 as the position.
    """
    x, y, _, values = get_cube(client, TILED, f"crs=native&bbox={native_bbox(0, 199, 0, 199)}&datetime={TIMES[0]}{query}")
    assert (len(y), len(x)) == (200 // step, 200 // step)
    assert not np.isnan(values).any()
    rows, columns = source_cells(x, y)
    np.testing.assert_array_equal(values[0] // 1000 // 4, rows // 4)
    np.testing.assert_array_equal(values[0] % 1000 // 4, columns // 4)


def test_cube_within_maxtilesinimage_with_a_lower_resolution(client: TestClient):
    """Every 2nd cell of an area of two tiles of level 1 is read from one tile of level 2: the values are of source cells in the same cell of 2 x 2"""
    x, y, _, values = get_cube(
        client, TILED, f"crs=native&bbox={native_bbox(10, 39, 30, 69)}&datetime={TIMES[0]}&resolution-x=20&resolution-y=15"
    )
    assert (len(y), len(x)) == (15, 20)
    rows, columns = source_cells(x, y)
    np.testing.assert_array_equal(values[0] // 1000 // 2, rows // 2)
    np.testing.assert_array_equal(values[0] % 1000 // 2, columns // 2)


@pytest.mark.parametrize("query", ["", "&resolution-x=4&resolution-y=3"])
def test_cube_outside_the_data_is_a_grid_without_values(client: TestClient, query):
    """A bbox north of the grid, where there are no tiles: the same grid without values as without tiles. The server used to crash."""
    query = f"bbox=-1,53,1,55&datetime={TIMES[1]}{query}"
    x, y, t, values = get_cube(client, TILED, query)
    x_untiled, y_untiled, t_untiled, values_untiled = get_cube(client, UNTILED, query)
    assert (x, y, t) == (x_untiled, y_untiled, t_untiled)
    assert np.isnan(values).all()
    assert np.isnan(values_untiled).all()
