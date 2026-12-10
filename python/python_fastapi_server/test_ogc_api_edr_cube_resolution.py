"""
The EDR cube examples of doc/tutorials/Configure_EDR_service.md: the default EPSG:4326 grid, crs=native,
resolution-x/resolution-y (number of positions) and resolution_x/resolution_y (cell size).

They run on the grid of the figures in that document: a rotated pole grid of 20 x 14 cells of 0.1 rotated degrees in
which every cell holds row * 100 + column, so a returned value tells exactly which source cell it came from. See
data/datasets/cube_resolution/create_cube_resolution.py.
"""

import os

import numpy as np
import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from fastapi.testclient import TestClient
from pyproj import CRS, Transformer

from main import app


@pytest.fixture(scope="session", autouse=True)
def ingest_data():
    os.environ["ADAGUC_CONFIG"] = os.path.join(os.environ["ADAGUC_PATH"], "data", "config", "adaguc.dataset.xml")
    AdagucTestTools().cleanTempDir()
    AdagucTestTools().cleanPostgres()
    for dataset in ("adaguc.tests.cube_resolution.xml", "adaguc.tests.lon360.xml"):
        status, _, _ = AdagucTestTools().runADAGUCServer(
            args=["--updatedb", "--config", os.environ["ADAGUC_CONFIG"] + "," + dataset],
            isCGI=False,
            showLogOnError=False,
            showLog=False,
        )
        assert status == 0


@pytest.fixture(name="client")
def fixture_client():
    yield TestClient(app)


CUBE_RESOLUTION_URL = "/edr/collections/adaguc.tests.cube_resolution.grid/cube?parameter-name=cell"
CUBE_RESOLUTION_LONLAT = CUBE_RESOLUTION_URL + "&bbox=4.4,51.6,5.6,52.4"
CUBE_RESOLUTION_NATIVE = CUBE_RESOLUTION_URL + "&crs=native&bbox=-0.77,-0.47,0.77,0.47"
CUBE_RESOLUTION_GRID = {"left": -1.0, "bottom": -0.7, "cellsize": 0.1, "columns": 20, "rows": 14}
CUBE_RESOLUTION_CRS = CRS.from_cf({"grid_mapping_name": "rotated_latitude_longitude", "grid_north_pole_latitude": 38.0, "grid_north_pole_longitude": -175.0})


def get_cube_resolution_coverage(client: TestClient, url: str):
    """The x and y values of a cube response, and its values as rows of y by columns of x (None is nan)"""
    resp = client.get(url)
    assert resp.status_code == 200, resp.text
    coverage = resp.json()
    x, y = coverage["domain"]["axes"]["x"]["values"], coverage["domain"]["axes"]["y"]["values"]
    assert coverage["ranges"]["cell"]["axisNames"][-2:] == ["y", "x"]
    values = np.array([np.nan if value is None else value for value in coverage["ranges"]["cell"]["values"]], dtype=float)
    return x, y, values.reshape(len(y), len(x))


@pytest.mark.parametrize(
    ("query", "columns", "rows"),
    [
        ("", list(range(2, 18)), list(range(2, 12))),  # every cell that intersects the bbox: 16 x 10
        ("&resolution-x=6&resolution-y=4", [3, 6, 9, 12, 15], [3, 6, 9]),  # 16 / 6 and 10 / 4, rounded up: every 3rd cell
        ("&resolution-x=3&resolution-y=2", [4, 10, 16], [4, 9]),  # every 6th cell in x, every 5th in y
        ("&resolution_x=0.32&resolution_y=0.2", [3, 6, 9, 12, 15], [2, 4, 6, 8, 10]),  # 3.2 cells is every 3rd, 2 cells every 2nd
        ("&resolution_x=0.5&resolution_y=0.4", [4, 9, 14], [3, 7, 11]),  # every 5th cell in x, every 4th in y
    ],
)
def test_cube_resolution_native_takes_every_nth_cell(client: TestClient, query, columns, rows):
    """crs=native: the positions are the centres of the expected native cells, and every value is the value of that cell"""
    x, y, values = get_cube_resolution_coverage(client, CUBE_RESOLUTION_NATIVE + query)
    grid = CUBE_RESOLUTION_GRID
    assert sorted(x) == pytest.approx([grid["left"] + (column + 0.5) * grid["cellsize"] for column in columns])
    assert sorted(y) == pytest.approx([grid["bottom"] + (row + 0.5) * grid["cellsize"] for row in rows])
    for j, y_value in enumerate(y):
        for i, x_value in enumerate(x):
            column = round((x_value - grid["left"]) / grid["cellsize"] - 0.5)
            row = round((y_value - grid["bottom"]) / grid["cellsize"] - 0.5)
            assert values[j, i] == row * 100 + column


def get_cube_resolution_default_size(bbox_width: float, bbox_height: float) -> tuple[int, int]:
    """The default EPSG:4326 grid: cells of the longitude/latitude extent of the whole source grid divided by its number of cells"""
    grid = CUBE_RESOLUTION_GRID
    right, top = grid["left"] + grid["columns"] * grid["cellsize"], grid["bottom"] + grid["rows"] * grid["cellsize"]
    to_lonlat = Transformer.from_crs(CUBE_RESOLUTION_CRS, "EPSG:4326", always_xy=True)
    steps = np.linspace(0, 1, 201)
    outline_x = np.concatenate([grid["left"] + steps * (right - grid["left"])] * 2 + [np.full(201, grid["left"]), np.full(201, right)])
    outline_y = np.concatenate([np.full(201, grid["bottom"]), np.full(201, top)] + [grid["bottom"] + steps * (top - grid["bottom"])] * 2)
    longitudes, latitudes = to_lonlat.transform(outline_x, outline_y)
    cellsize_x = (longitudes.max() - longitudes.min()) / grid["columns"]
    cellsize_y = (latitudes.max() - latitudes.min()) / grid["rows"]
    return int(bbox_width / cellsize_x + 0.5), int(bbox_height / cellsize_y + 0.5)


@pytest.mark.parametrize(
    ("query", "size"),
    [
        ("", None),  # the default cell size, from the extent of the source grid
        ("&resolution-x=6&resolution-y=4", (6, 4)),  # cells of 1.2 / 6 = 0.2 and 0.8 / 4 = 0.2 degrees
        ("&resolution_x=0.25&resolution_y=0.25", (5, 3)),  # 1.2 / 0.25 = 4.8 and 0.8 / 0.25 = 3.2, rounded: cells of 0.24 x 0.267
    ],
)
def test_cube_resolution_epsg4326_divides_the_bbox(client: TestClient, query, size):
    """EPSG:4326: the bbox is divided into a whole number of cells, and the positions are their centres, half a cell inside the bbox"""
    left, bottom, width, height = 4.4, 51.6, 1.2, 0.8
    if size is None:
        size = get_cube_resolution_default_size(width, height)
        assert size == (7, 8)
    x, y, _ = get_cube_resolution_coverage(client, CUBE_RESOLUTION_LONLAT + query)
    assert sorted(x) == pytest.approx([left + (i + 0.5) * width / size[0] for i in range(size[0])])
    assert sorted(y) == pytest.approx([bottom + (j + 0.5) * height / size[1] for j in range(size[1])])


@pytest.mark.parametrize(
    "query",
    [
        # The bbox of the figures, shifted 0.03 degrees: with the bbox of the figures most positions lie on a cell edge of this grid
        "&bbox=4.43,51.63,5.63,52.43",  # the default grid of 7 x 8 cells
        "&bbox=4.43,51.63,5.63,52.43&resolution-x=6&resolution-y=4",
        "&bbox=4.43,51.63,5.63,52.43&resolution_x=0.25&resolution_y=0.25",
        "&bbox=4.4,51.6,5.6,52.4&resolution-x=200&resolution-y=150",  # many positions in every source cell
        "&bbox=3,51,7,53&resolution-x=300&resolution-y=300",  # larger than the source grid: positions outside it have no value
    ],
)
def test_cube_resolution_epsg4326_takes_the_source_cell_at_each_position(client: TestClient, query):
    """
    EPSG:4326 is nearest neighbour: every value is the value of the source cell that the position lies in, and a position
    outside the source grid has no value. adaguc-server draws every source cell with straight edges between its corners,
    while the edges of a rotated pole cell are a little curved in longitude/latitude. So a position within 2 percent of a
    cell from a cell edge can get the value of the cell on the other side of that edge.
    """
    x, y, values = get_cube_resolution_coverage(client, CUBE_RESOLUTION_URL + query)
    grid = CUBE_RESOLUTION_GRID
    longitudes, latitudes = np.meshgrid(x, y)
    native_x, native_y = Transformer.from_crs("EPSG:4326", CUBE_RESOLUTION_CRS, always_xy=True).transform(longitudes, latitudes)
    # The position in cells from the lower left corner of the grid
    cell_x, cell_y = (native_x - grid["left"]) / grid["cellsize"], (native_y - grid["bottom"]) / grid["cellsize"]

    def cell_at(shift_x: float, shift_y: float):
        column, row = np.floor(cell_x + shift_x), np.floor(cell_y + shift_y)
        inside = (column >= 0) & (column < grid["columns"]) & (row >= 0) & (row < grid["rows"])
        return np.where(inside, row * 100 + column, np.nan)

    def same(a, b):
        return (a == b) | (np.isnan(a) & np.isnan(b))

    # Away from the cell edges every value is exactly the source cell at its position
    edge = 0.02
    distance_to_edge = np.minimum(np.minimum(cell_x % 1, 1 - cell_x % 1), np.minimum(cell_y % 1, 1 - cell_y % 1))
    clear_of_edges = distance_to_edge > edge
    wrong = clear_of_edges & ~same(values, cell_at(0, 0))
    assert not wrong.any(), f"{np.count_nonzero(wrong)} of {values.size} values are not of the source cell at their position"
    # Next to a cell edge it is that cell or the one on the other side of the edge
    either_side = np.zeros(values.shape, dtype=bool)
    for shift_x in (-edge, 0, edge):
        for shift_y in (-edge, 0, edge):
            either_side |= same(values, cell_at(shift_x, shift_y))
    assert either_side.all(), f"{np.count_nonzero(~either_side)} of {values.size} values are not of a source cell next to their position"
    assert np.count_nonzero(clear_of_edges) > 0.5 * values.size and np.count_nonzero(~np.isnan(values)) > 10


@pytest.mark.parametrize(
    "bbox",
    [
        (0, 45, 20, 60),  # east of Greenwich
        (-100, 30, -80, 45),  # the western hemisphere: longitudes 260 to 280 of the file
        (-10, 40, 10, 55),  # across Greenwich: the last and the first columns of the file
        (160, -10, 180, 10),  # up to the date line
        (-180, -10, -160, 10),  # from the date line
        (5, 50, 10, 55),  # one cell
        (-75, 40, -70, 45),  # one cell in the western hemisphere
        (-180, -90, 180, 90),  # the whole world
        (0, -90, 360, 90),  # the whole world, with the longitudes of the file
        (170, -10, 190, 10),  # across the date line, to the east
        (-190, -10, -170, 10),  # across the date line, to the west
        (180, 0, 360, 45),  # the western hemisphere as 180 to 360
        (350, 40, 370, 55),  # across Greenwich, a whole turn to the east
        (-360, -90, 0, 90),  # the whole world, to the west
        (-90, -30, 450, 30),  # one and a half times around the world
    ],
)
def test_cube_of_a_grid_from_0_to_360_degrees(client: TestClient, bbox):
    """
    A grid in longitude and latitude from 0 to 360 degrees, as many global models have. adaguc-server puts it in the
    order of -180 to 180 after reading it, so it reads such a grid as a whole, also for a part of the world. Every cell
    of a cube is the cell of the file at its longitude and latitude, whatever part of the world is asked for. The cells
    of this file hold row * 1000 + column, see data/datasets/lon360.

    A bbox can reach beyond 180 degrees east or west, like 0 to 360 or 170 to 190: the world repeats there.
    """
    cellsize = 5
    url = "/edr/collections/adaguc.tests.lon360.world/cube?parameter-name=cell&bbox=" + ",".join(str(value) for value in bbox)
    x, y, values = get_cube_resolution_coverage(client, url + f"&resolution_x={cellsize}&resolution_y={cellsize}")
    assert len(x) == (bbox[2] - bbox[0]) // cellsize and len(y) == (bbox[3] - bbox[1]) // cellsize
    longitudes, latitudes = np.meshgrid(x, y)
    expected = np.floor((latitudes + 90) / cellsize) * 1000 + np.floor(np.mod(longitudes, 360) / cellsize)
    assert np.array_equal(values, expected), f"{np.count_nonzero(values != expected)} of {values.size} cells are not the cell of the file at their position"


@pytest.mark.parametrize("turn", [360, -360])
def test_cube_of_a_bbox_a_whole_turn_around_the_world(client: TestClient, turn):
    """
    A bbox with longitudes beyond 180 degrees east or west, on a grid in another projection: the world repeats, so the
    values are those of the same bbox between -180 and 180. Only the longitudes of the positions differ, by 360 degrees.
    """
    query = "&resolution-x=60&resolution-y=40"
    x, y, values = get_cube_resolution_coverage(client, CUBE_RESOLUTION_URL + "&bbox=3,51,7,53" + query)
    turned_x, turned_y, turned_values = get_cube_resolution_coverage(client, CUBE_RESOLUTION_URL + f"&bbox={3 + turn},51,{7 + turn},53" + query)
    assert list(turned_x) == pytest.approx([value + turn for value in x])
    assert list(turned_y) == pytest.approx(list(y))
    assert np.count_nonzero(~np.isnan(values)) > 100
    assert np.array_equal(turned_values, values, equal_nan=True)
