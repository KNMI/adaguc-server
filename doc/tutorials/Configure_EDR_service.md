# Configure an EDR timeseries service using AdagucServer

- [Back to readme](./Readme.md)
- [Configuration details for EDR](../configuration/EDRConfiguration/EDR.md)

## Prerequisites

Make sure adaguc-server is running, follow the instructions at [Starting the adaguc-server with docker](../Running.md)

## Step 1: Copy a file with timesteps into the adaguc-data folder

Copy the file from the adaguc-server repository under `data/datasets/forecast_reference_time/HARM_N25_20171215090000_dimx16_dimy16_dimtime49_dimforecastreferencetime1_varairtemperatureat2m.nc` into the configured adaguc-data folder:

```bash
cp ${ADAGUC_PATH}/data/datasets/forecast_reference_time/HARM_N25_20171215090000_dimx16_dimy16_dimtime49_dimforecastreferencetime1_varairtemperatureat2m.nc ${ADAGUC_DATA_DIR}
```

## Step 2: Configure a dataset for this datafile, including EDR support

Create the following file at the filepath `$ADAGUC_DATASET_DIR/edr.xml`. You can also consider changing `<FilePath>` to `/data/adaguc-data/*.nc`.

```xml
<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
    <!-- Styles -->
    <Style name="temperature">
        <Legend fixedclasses="true" textformatting="%0.0f" tickinterval="2">bluewhitered</Legend>
        <Min>-10</Min>
        <Max>10</Max>
    </Style>

    <!-- Layers -->
    <Layer type="database">
        <Name>my_temperature</Name>
        <Title>Temperature</Title>
        <Abstract>The temperature at 2m height</Abstract>
        <Group collection="mycollection" />
        <FilePath>/data/adaguc-data/tutorial/HARM_N25_20171215090000_dimx16_dimy16_dimtime49_dimforecastreferencetime1_varairtemperatureat2m.nc</FilePath>
        <Variable units="Celsius" long_name="air_temperature">air_temperature__at_2m</Variable>
        <Styles>temperature</Styles>
    </Layer>
</Configuration>
```

For the given example this will result in the following parameter name definition:

```json
"parameter_names": {
  "my_temperature": {
    "type": "Parameter",
    "id": "my_temperature",
    "label": "Temperature",
    "description": "The temperature at 2m height",
    "unit": {
      "symbol": {
        "value": "Celsius",
        "type": "http://www.opengis.net/def/uom/UCUM"
      }
    },
    "observedProperty": {
      "id": "https://vocab.nerc.ac.uk/standard_name/air_temperature",
      "label": "air_temperature"
    }
  }
}
```

## Step 3: Scan the new data

```bash
docker exec -i -t my-adaguc-server scan.sh -d edr
```

## Step 4: Check if the EDR endpoint works

The EDR endpoint is at `/edr/collections`. This will list all the configured collections.

You can find the collection from above under `edr.mycollection`. This EDR collection name is a combination of the dataset name (`edr`) and the "group collection" (`mycollection`).

The following examples test the `/collections`, `/instances`, `/position` and the `/cube` EDR calls:
- https://yourhostname/edr/collections
- https://yourhostname/edr/collections/edr.mycollection
- https://yourhostname/edr/collections/edr.mycollection/instances
- https://yourhostname/edr/collections/edr.mycollection/instances/201712150900
- https://yourhostname/edr/collections/edr.mycollection/instances/201712150900/position?coords=POINT(4.782%2052.128)&datetime=2017-12-15T09:00Z/2017-12-17T09:00Z&parameter-name=my_temperature&crs=EPSG:4326&f=CoverageJSON
- https://yourhostname/edr/collections/edr.mycollection/instances/201712150900/cube?bbox=5,52,7,54&datetime=2017-12-15T09:00Z/2017-12-17T09:00Z&parameter-name=my_temperature&crs=EPSG:4326&f=CoverageJSON


You can also try pasting your EDR endpoint https://yourhostname/edr/collections in https://labs.metoffice.gov.uk/edr/static/html/query.html.


See:

![](2023-11-23-AdagucServer_EDR_In_MetOffice_EDR_Viewer.png)

## Resolution of cube queries

The `bbox` of a cube query is `minx,miny,maxx,maxy` in the coordinates of the `crs` parameter: longitude first, then
latitude, also with `crs=EPSG:4326`.

In EPSG:4326 the bbox can reach beyond 180 degrees east or west: the world repeats there. `bbox=170,-10,190,10` is a
cube across the date line, and `bbox=0,-90,360,90` is the whole world with longitudes from 0 to 360, as many global
models store them. The x values of the response are the longitudes of the bbox, so they are above 180 there. This
works for every source grid, whatever its projection or its own range of longitudes.

A cube query accepts two kinds of resolution parameters, both for EPSG:4326 and for `crs=native`. They cannot be
combined:

- **`resolution-x` and `resolution-y` (EDR):** the number of positions in x and y, as defined by
  [OGC API EDR 1.2](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-x-response). In
  EPSG:4326 they set the width and height of the grid, and they must be given together. The positions are the cell
  centres of that grid, so they lie half a cell inside the bbox, not on its edges. `0`, or leaving them out, gives
  the default resolution, see below. With `crs=native` they give every n-th cell of the native grid, see below. The
  largest value is 20000.
- **`resolution_x` and `resolution_y` (ADAGUC extension, not part of EDR):** the cell size in the units of the `crs`:
  degrees for EPSG:4326, and native units (like metres or rotated degrees) for `crs=native`, see below. They must be
  larger than 0, and in EPSG:4326 they must be given together. In EPSG:4326 the bbox is divided into a whole number
  of cells: its size divided by the cell size, rounded to the nearest whole number. So the cells can be a little
  larger or smaller than asked for. A cell size larger than the bbox gives one cell. Note the underscore: these are
  not the same as the EDR parameters with a hyphen.

An invalid value, like a negative number or a number above 20000, returns HTTP 400.

```text
/edr/collections/edr.mycollection/cube?bbox=5,52,7,54&parameter-name=my_temperature&resolution-x=20&resolution-y=20
/edr/collections/edr.mycollection/cube?bbox=5,52,7,54&parameter-name=my_temperature&resolution_x=0.1&resolution_y=0.1
```

### Default resolution

Without resolution parameters, or with `resolution-x=0&resolution-y=0`, the grid depends on the `crs`:

- **`crs=native`:** every cell of the native grid that intersects the bbox. This is the resolution the data is stored
  in.
- **EPSG:4326 (also without `crs`):** a regular longitude/latitude grid that covers the bbox, filled with nearest
  neighbour. The cell size is the longitude/latitude extent of the whole source grid, divided by its number of cells
  in x and in y. The number of cells is then rounded to fit the bbox, so the cell size can differ a little between
  requests.
  - For data on a regular longitude/latitude grid this is the cell size of the data. The cells are aligned to the
    bbox, not to the cells of the data.
  - For a rotated pole or projected grid it is a different grid than the data is stored in. For example, a rotated
    pole grid of 0.11 rotated degrees over the Netherlands gives cells of about 0.19 degrees longitude by 0.11 degrees
    latitude. Some source cells are then used twice and others are left out. Use `crs=native` to get the cells of the
    data.

The figures below show a source grid that is turned against longitude/latitude, as a rotated pole or projected grid
is. They are schematic, but the cells are calculated with the rules of adaguc-server. The source grid has 20 x 14
cells of 0.1 native units. The numbers on the axes are the values of the bbox: left and right on the x axis, bottom
and top on the y axis.

The examples of the figures are tested on a real rotated pole grid of this size, in which every cell holds its own
cell number, so a returned value tells which source cell it came from:

- [test_ogc_api_edr_cube_resolution.py](../../python/python_fastapi_server/test_ogc_api_edr_cube_resolution.py) does
  the requests of the figures through EDR, on the dataset `adaguc.tests.cube_resolution`. Its data is made with
  [create_cube_resolution.py](../../data/datasets/cube_resolution/create_cube_resolution.py).
- [testnetcdfdatawriter.cpp](../../adagucserverEC/testnetcdfdatawriter.cpp) tests the same grids and values in the
  WCS writer of adaguc-server, which EDR cube uses.

The requests with `crs=native` and with resolution parameters return the positions of the figures. Only the default
EPSG:4326 grid differs, 7 x 8 cells instead of 10 x 6, because that grid is not turned 15 degrees against
longitude/latitude.

![EDR cube in EPSG:4326: a regular longitude/latitude grid over the bbox, on top of the turned source grid](edr_cube_epsg4326.svg)

*EPSG:4326: the bbox is divided into a regular longitude/latitude grid. Every response cell gets the value of the
source cell that its centre lies in (nearest neighbour, the values are not interpolated). The positions are not the
cell centres of the source grid, and some source cells are not used. A position within about 1 percent of a cell
from a cell edge can get the value of the cell on the other side of that edge.*

![EDR cube with crs=native: the cells of the source grid that intersect the bbox](edr_cube_native.svg)

*`crs=native`: the bbox is in native coordinates. Every source cell that intersects it is returned, at its own centre.*

### With `resolution-x` and `resolution-y`

![EDR cube with resolution-x and resolution-y, in EPSG:4326 and with crs=native](edr_cube_resolution.svg)

*Left, EPSG:4326, `bbox=4.4,51.6,5.6,52.4`: `resolution-x=6&resolution-y=4` gives a grid of 6 x 4 cells over the
bbox. The bbox is 1.2 degrees wide, so the cells are 1.2 / 6 = 0.2 degrees. The positions are the centres of those
cells, half a cell inside the bbox. Most source cells are not used. Middle, `crs=native`,
`bbox=-0.77,-0.47,0.77,0.47`: the bbox touches 16 x 10 native cells of 0.1, from -0.8 to 0.8 in x. The same
`resolution-x=6&resolution-y=4` gives every 3rd cell in x (16 / 6 = 2.7, rounded up) and in y (10 / 4 = 2.5, rounded
up), the middle cell of each block of 3 x 3 cells. That is 5 x 3 positions, not 6 x 4: every 2nd cell would give
8 x 5 positions, more than asked for. Right, coarser: `resolution-x=3&resolution-y=2` gives every 6th cell in x
(16 / 3 = 5.3, rounded up) and every 5th in y (10 / 2), so 3 x 2 positions.*

### With `resolution_x` and `resolution_y` (cell size)

![EDR cube with resolution_x and resolution_y, the cell size, in EPSG:4326 and with crs=native](edr_cube_cellsize.svg)

*Left, EPSG:4326, `bbox=4.4,51.6,5.6,52.4`: `resolution_x=0.25&resolution_y=0.25` gives 5 x 3 cells (1.2 / 0.25 =
4.8 and 0.8 / 0.25 = 3.2, rounded to the nearest whole number). The cells are 0.24 x 0.267 degrees, so that they fit
the bbox. Middle, `crs=native`, `bbox=-0.77,-0.47,0.77,0.47`: `resolution_x=0.32&resolution_y=0.2` on native cells
of 0.1 gives blocks of 3 x 2 cells (0.32 / 0.1 = 3.2, rounded to 3, and 0.2 / 0.1 = 2) and the middle cell of each
block, so 5 x 5 positions on 16 x 10 cells. A block of an even number of cells, here 2 in y, lies half a cell lower,
so that its centre is still the centre of a native cell. Right, coarser: `resolution_x=0.5&resolution_y=0.4` gives
blocks of 5 x 4 cells, so 3 x 3 positions. The bbox does not change the size of the blocks, only how many fit.*

### Example with a real grid

These are responses of adaguc-server for a rotated pole grid over the Netherlands of 26 x 28 cells of 0.11 rotated
degrees: the test dataset `adaguc.tests.rotatedpole_edr`, with the file `data/datasets/test_rotated_pole_RACMO.nc`.
The bbox `4,51,7,53` in longitude/latitude covers about the same area as the bbox `-0.9,-1.75,0.95,0.25` in the
rotated coordinates of the grid. Each request starts with:

```text
/edr/collections/adaguc.tests.rotatedpole_edr.rotatedpole/cube?parameter-name=pr_adjust
```

| Rest of the request | Positions (x by y) | Distance between positions | First x values |
|---|---|---|---|
| `&bbox=4,51,7,53` | 16 x 18 | 0.1875 x 0.1111 degrees | 4.09375, 4.28125, 4.46875 |
| `&bbox=4,51,7,53&resolution-x=6&resolution-y=4` | 6 x 4 | 0.5 x 0.5 degrees | 4.25, 4.75, 5.25 |
| `&bbox=4,51,7,53&resolution_x=0.5&resolution_y=0.5` | 6 x 4 | 0.5 x 0.5 degrees | 4.25, 4.75, 5.25 |
| `&crs=native&bbox=-0.9,-1.75,0.95,0.25` | 18 x 19 | 0.11 x 0.11 rotated degrees: every cell | -0.87, -0.76, -0.65 |
| `&crs=native&bbox=-0.9,-1.75,0.95,0.25&resolution-x=6&resolution-y=4` | 6 x 4 | 0.33 x 0.55: every 3rd cell in x, every 5th in y | -0.76, -0.43, -0.1 |
| `&crs=native&bbox=-0.9,-1.75,0.95,0.25&resolution-x=9&resolution-y=9` | 9 x 6 | 0.22 x 0.33: every 2nd cell in x, every 3rd in y | -0.87, -0.65, -0.43 |
| `&crs=native&bbox=-0.9,-1.75,0.95,0.25&resolution_x=0.33&resolution_y=0.33` | 6 x 6 | 0.33 x 0.33: every 3rd cell | -0.76, -0.43, -0.1 |

- **EPSG:4326, first three rows:** the positions are longitudes and latitudes, half a cell inside the bbox: 4.25 is
  half of 0.5 degrees from 4. They are not cell centres of the rotated grid.
- **`crs=native`, last four rows:** the bbox holds 18 x 19 native cells, and every x value is the centre of a native
  cell (-0.87, -0.76, -0.65 and so on).
- **`resolution-x=9&resolution-y=9`:** in x, 18 cells / 9 gives every 2nd cell and 9 positions. In y, 19 cells / 9
  is 2.1, rounded up to every 3rd cell, which gives 6 positions instead of 9.

### Limit on the size of a cube

A cube query of a large area, many time steps and many levels can ask for more values than a server should read
and return in one request. Set the environment variable `ADAGUC_EDR_CUBE_MAX_CELLS` to the largest number of values
that a cube query returns for one parameter: the number of positions in x times the number in y, for every time
step, level and other dimension value. With `ADAGUC_EDR_CUBE_MAX_CELLS=1000000`, a cube of 500 x 400 positions
returns up to 5 time steps of one level, or one time step of 5 levels, of each parameter.

A cube with more values returns HTTP 413, as
[OGC API EDR](https://docs.ogc.org/is/19-086r6/19-086r6.html#http-status-codes) describes, with a message that tells
how many values were asked for and what the limit is:

```json
{
  "code": "413",
  "description": "The cube of parameter my_temperature has 4000000 values: 500 x 400 positions for 20 time steps, levels or other dimension values. That is more than the maximum of 1000000 values for a parameter of a cube query. Ask for a smaller bbox, for fewer time steps or levels, or for fewer positions with resolution-x and resolution-y."
}
```

The limit is for each parameter of the query, not for all parameters together, and it is checked before any data
is read. Without the variable there is no limit other than 20000 positions in x and in y, and the `maxquerylimit`
of the layer for the number of time steps and levels.

### Differences from OGC API EDR

`resolution-x` and `resolution-y` follow these requirements of [OGC API EDR 1.2](https://docs.ogc.org/is/19-086r9/19-086r9.html), with the differences below:

- `resolution-x`: [A.60, definition](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-x-definition) and
  [A.61, response](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-x-response)
- `resolution-y`: [A.63, definition](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-y-definition) and
  [A.64, response](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-y-response)

The response requirements say what the server returns: the number of positions, what `0` means, and HTTP 400 for an
invalid value.

- **`0` in EPSG:4326:** EDR says that `0` returns all available data at the stored resolution. ADAGUC does that with
  `crs=native`. In EPSG:4326, `0` gives the default grid described above, which is resampled when the data is not on a
  longitude/latitude grid.
- **Positions and the bbox:** EDR counts the positions between and including the minimum and maximum coordinates.
  ADAGUC returns cell centres: half a cell inside the bbox in EPSG:4326, and the centres of native cells with
  `crs=native`.
- **Number of positions with `crs=native`:** EDR expects exactly the requested number of positions
  ([abstract test B.96](https://docs.ogc.org/is/19-086r9/19-086r9.html#ats_core_rc-resolution-x-response-cube)). ADAGUC returns
  every n-th native cell, so at most that number. For example, `resolution-x=10` on a grid of 26 cells gives 9
  positions (every 3rd cell). In EPSG:4326 the number is exact.
- **Given together in EPSG:4326:** EDR defines `resolution-x` and `resolution-y` separately. In EPSG:4326 ADAGUC needs
  both; one of them alone returns HTTP 400. With `crs=native` one of them alone is accepted.
- **Positions or intervals:** EDR calls `resolution-x` a number of positions and `resolution-y` a number of
  intervals. ADAGUC treats both as a number of positions.
- **`resolution-z`** ([A.65](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-z-definition) and
  [A.66](https://docs.ogc.org/is/19-086r9/19-086r9.html#req_edr_resolution-z-response)): not supported. It has no effect on the response.


## Precision of the values of cube queries

The values in a cube response are written with the digits the data has, not with the noise of how they are stored:
`3.8` for packed data that unpacks to `3.8000000000000003` (rounded to 12 significant digits), and `-21.036102` for
the 32 bit float `-21.036102294921875` (the fewest digits that give the same 32 bit float).
The coordinates of the axes are written the same way. This makes the response about half as long, and about a tenth
smaller after compression. Very small and very large numbers can be written with or without an exponent, like
`0.000007885123` and `6.7315237e+15`; both are valid JSON numbers. A 32 bit float loses nothing: the value written gives the same 32 bit float. A 64 bit value changes by at
most 5 parts in 10^12, far less than the precision of packed data or of a measurement, so a 64 bit value that really has
more than 12 significant digits loses the digits after the 12th. Whole numbers below 10^15, like counts, identifiers or
times in milliseconds, are written as they are.

## CoverageJSON of cube queries

A cube query returns CoverageJSON: a `Coverage` with domain type `Grid`, or a `CoverageCollection` of them for more
than one parameter or for a dimension like ensemble member. The responses of the tests are valid against the
[JSON schema](https://schemas.opengis.net/covjson/1.0/coveragejson.json) of the
[OGC CoverageJSON standard 1.0](https://docs.ogc.org/cs/21-069r2/21-069r2.html).

- **Names:** a range and its parameter have the name of the requested `parameter-name`. A layer with more than one
  variable, like wind components, gives a coverage for each variable, named `<parameter>.<variable>`, for example
  `wind-hagl.speed_component`, as position queries do.
- **Units:** the unit of a parameter is the unit of the returned values: the unit of the layer configuration, also
  after a unit conversion.
- **Reference systems:** `x` and `y`, `t` and `z` each have a reference system. The vertical one has no id, but a
  description with the name of the vertical dimension. For EPSG:4326 the `referencing` lists `y` before `x`, the axis
  order of that CRS; the values of the `x` axis are always longitudes or eastings.
- **Media type:** the response has `Content-Type: application/vnd.cov+json`, as the standard and OGC API EDR 1.2
  name it. Before, it was `application/prs.coverage+json`, the media type of CoverageJSON before it became an OGC
  standard. This holds for position, trajectory and locations queries too. The `f` parameter accepts `CoverageJSON`
  and both media types.
- **Order of the axes:** the `axisNames` of a range are `t`, `z`, `y`, `x`, the order that the standard recommends,
  whatever the order of the dimensions in the data. `x` is always the last axis and `y` the one before it.

These points differ from the standard:

- **Axes of one value:** the standard recommends to leave an axis with one value out of `axisNames`. The cube keeps
  them, so `axisNames` and `shape` always have every axis of the domain.
- **Rotated pole grids with `crs=native`:** see [below](#cube-queries-on-the-native-grid-crsnative). CoverageJSON has
  no reference system type for a rotated pole.
- **Dimensions like ensemble member:** a `Grid` cannot have such an axis, so every value of the dimension is a
  coverage of its own, with the value in a `custom:<dimension>` member of its domain. `custom` is not a registered
  prefix of CoverageJSON.

## Cube queries on the native grid (`crs=native`)

By default `/cube` resamples the data to a regular EPSG:4326 grid with nearest neighbour. The values are real values,
but they are not at the cell centres of the source grid. For a rotated pole or projected grid, some source cells can
also be left out. The figures under [Default resolution](#default-resolution) show the difference. With `crs=native`
the cube returns the cells of the source grid itself, without resampling:

```text
/edr/collections/edr.mycollection/instances/201712150900/cube?bbox=100000,400000,250000,550000&datetime=2017-12-15T09:00Z&parameter-name=my_temperature&crs=native
```

- **Availability:** a collection offers `native` only when all its EDR parameters share one projection, and that
  projection is not EPSG:4326. Their grids can differ in extent or cell size. It is then listed in the `crs` list of
  the collection, and in the `crs_details` of the cube query with the WKT of the projection.
- **bbox:** the values are in the coordinates of the native grid, not in longitude/latitude. In this example these
  are metres in the Dutch RD grid (EPSG:28992). For a rotated pole grid they are rotated degrees. Every cell that
  intersects the bbox is returned. To choose a bbox without converting coordinates, use the extent of the native grid
  in its `crs_details` entry (see below). To convert longitude/latitude yourself, use the WKT, for example with pyproj.
- **Native extent (ADAGUC extension):** the `native` entry in `crs_details` also gives the extent of the grid in
  native coordinates. EDR only defines `crs` and `wkt` in `crs_details`; these members are added by ADAGUC, so generic
  EDR clients do not use them:
  - `bbox`: `minx, miny, maxx, maxy` of the outer cell edges. Requesting this bbox returns the whole grid. When the
    parameters have different grids in the same projection, the bbox covers all of them.
  - `cellsize`: the cell size in x and y, and `size`: the number of cells in x and y. These are only given when all
    parameters of the collection have the same grid.

  ```json
  "crs_details": [
    { "crs": "EPSG:4326", "wkt": "GEOGCS[\"WGS 84\",...]" },
    {
      "crs": "native",
      "wkt": "GEOGCRS[\"undefined\",...,DERIVINGCONVERSION[\"Pole rotation (netCDF CF convention)\",...]]",
      "bbox": [-1.475, -2.155, 1.385, 0.925],
      "cellsize": [0.11, 0.11],
      "size": [26, 28]
    }
  ]
  ```

- **Response:** the `x` and `y` axes are the cell centres of the native grid. The CoverageJSON `referencing` gives the
  EPSG id of the grid when there is one. CoverageJSON has no way to give a CRS as WKT, so a grid without an EPSG id,
  like a rotated pole grid, has only a `type` and no `id`. Its WKT is in the `native` entry of `crs_details`, given as
  a CF rotated pole.
- **Fewer cells:** with `resolution-x`/`resolution-y` (the number of positions) the cube returns every n-th cell of
  the native grid, for at most that many positions. The values stay cells of the native grid, without interpolation:
  the middle cell of each block of n cells. So the positions are not exactly at the bbox edges, as EDR describes for
  interpolated data. `0`, or at least as many positions as there are cells, gives every cell.
  With `resolution_x`/`resolution_y` (the cell size in native units) the cell size is rounded to a whole number of
  native cells, and the cube returns every n-th cell in the same way. For example, `resolution_x=0.33` on a grid of
  0.11 rotated degrees gives every 3rd cell. A cell size larger than the bbox gives one cell.
  Both kinds can also be given for one axis only; the other axis then keeps every cell.
- **Step size:** which n you get follows from the resolution and the native cell size, and for
  `resolution-x`/`resolution-y` also from the bbox. The native cell size is the `cellsize` of the `native` entry in
  `crs_details`.
  - `resolution-x`/`resolution-y` (number of positions): n is the number of cells in the bbox divided by the number
    of positions, rounded up. The number of cells in the bbox is its width divided by the native cell size. So the
    same `resolution-x` gives a larger step for a wider bbox.
  - `resolution_x`/`resolution_y` (cell size): n is the cell size divided by the native cell size, rounded to the
    nearest whole number. The bbox does not change the step.

  For example, a bbox from -10 to 30 degrees on a grid with cells of 4 degrees holds 10 cells. Every 2nd cell is
  `resolution-x=5` (10 / 5 = 2) or `resolution_x=8` (8 / 4 = 2). Both give 5 positions. `resolution_x=4` is the cell
  size of the data and gives every cell.
- **Errors (HTTP 400):** a bbox outside the grid and a collection without `native` return 400. `/position` and
  `/trajectory` refuse `crs=native`, because their coordinates are longitude/latitude.

Without `crs`, or with any spelling of EPSG:4326 (`EPSG:4326`, `CRS84`, `OGC:CRS84` or their URIs), the cube returns
EPSG:4326 as before. Other values return HTTP 400.

The response to the example above, shortened. The `x` and `y` values are the cell centres of the RD grid in metres,
and the `referencing` names the grid by its EPSG id:

```json
{
  "type": "Coverage",
  "domain": {
    "type": "Domain",
    "domainType": "Grid",
    "axes": {
      "x": { "values": [89358.73, 140129.71, 190900.69, 241671.67] },
      "y": { "values": [526168.54, 477279.61, 428390.67, 379501.74] },
      "t": { "values": ["2017-12-15T09:00:00Z"] }
    },
    "referencing": [
      {
        "coordinates": ["x", "y"],
        "system": { "type": "ProjectedCRS", "id": "http://www.opengis.net/def/crs/EPSG/0/28992" }
      },
      {
        "coordinates": ["t"],
        "system": { "type": "TemporalRS", "calendar": "Gregorian" }
      }
    ]
  },
  "ranges": {
    "my_temperature": {
      "type": "NdArray",
      "dataType": "float",
      "axisNames": ["t", "y", "x"],
      "shape": [1, 4, 4],
      "values": [6.22, 1.46, 2.07, 1.86, 3.79, 2.20, 1.87, 2.23, 2.09, 2.32, 2.70, 2.27, 2.72, 2.72, 2.53, 2.57]
    }
  }
}
```

A grid without an EPSG id, like a rotated pole grid, has no `id`. The `x` and `y` values are then rotated longitudes
and latitudes, and the WKT of the `native` entry in `crs_details` tells how to convert them:

```json
"system": { "type": "GeographicCRS" }
```

Generic CoverageJSON clients treat a `GeographicCRS` as plain longitude/latitude, so they draw a rotated pole grid in
the wrong place. Use the WKT from `crs_details` to convert the coordinates.

## Soundings: position or cube

A sounding is all levels at one location, for one or more time steps. Both a position query and a cube query of one
cell return it, with the same values:

```text
/edr/collections/edr.mycollection/position?coords=POINT(5.18 52.1)&parameter-name=my_temperature&z=*&datetime=2026-11-19T10:00:00Z/2026-11-19T12:00:00Z
/edr/collections/edr.mycollection/cube?bbox=5.1795,52.0995,5.1805,52.1005&resolution-x=1&resolution-y=1&parameter-name=my_temperature&z=*&datetime=2026-11-19T10:00:00Z/2026-11-19T12:00:00Z
```

**Prefer a position query for soundings.** Both read only the cells that they need, but position is made for one
location and is up to one and a half times as fast, see the table below.

The two differ in these ways:

- **Shape of the response:** position returns a coverage for every parameter and time step, a `VerticalProfile` with
  the axes `z` and `t`. Cube returns one `Grid` coverage for every parameter, with the axes `t`, `z`, `y` and `x`.
- **Without `datetime`:** position returns the default time step of the layer. Cube asks for all time steps, which can
  be more than the `maxquerylimit` of the layer allows for all levels together: the cube then returns HTTP 400, and
  the reason is in the log of the server only. Give a `datetime` with a cube query for a sounding.
- **Without `z`:** both return all levels.

A cube query of a part of the grid reads only that part of the files, with a few cells around it. Before, it read
the whole grid for every time step and level, which made a cube of one cell with many levels take seconds.

Measured on a model with 90 levels on a grid of 676 x 564 cells, in NetCDF files of one time step each, compressed in
chunks of 60 x 60 cells with all 90 levels. One location, all 90 levels:

| Query | 1 time step, 1 parameter | 22 time steps, 1 parameter | 22 time steps, 5 parameters |
|---|---|---|---|
| position | 0.07 s | 0.2 s | 0.45 s |
| cube, EPSG:4326 or `crs=native` | 0.07 s | 0.27 s | 0.7 s |
| cube before, reading the whole grid | 17 s | | |

A cube query asks adaguc-server for its parameters together, in one request, when they have the same grid, time
steps, levels and other dimensions: the files of a model, which hold all its parameters, are then opened once and
not again for every parameter. Parameters that differ in those are asked for one after the other, as are the
parameters of a layer with more than one variable (like wind components) and layers of the same variable (like the
wind speed in two units). The parameters are returned in the order in which they were asked for.

A cube of a larger area of such files still reads many chunks for every level. Set `ADAGUC_CHUNK_CACHE_MB` then, see
[EnvironmentVariablesAndExitCodes.md](../EnvironmentVariablesAndExitCodes.md): without it a chunk that holds more
than one level is decompressed again for every level.

## EDR on tiled layers, like satellite imagery

A layer with [TileSettings](../configuration/TileSettings.md) can be an EDR collection like any other layer. This is
meant for large grids, like the full disk of a geostationary satellite. For the client there is no difference: the
server reads a few small tiles instead of the whole grid. On a grid of 11136 x 11136 cells (Meteosat Third Generation)
a cube query of a few hundred cells in x and y takes about 0.2 seconds with tiles, and 3 to 10 seconds without.

```xml
<Layer type="database">
  <Group collection="mycollection" />
  <Name>tcwv</Name>
  <Variable>tcwv</Variable>
  <FilePath filter="^S_NWC_WV09_MTI1_GLOBAL-NR.*\.nc$">/data/adaguc-data/NWCSAF/</FilePath>
  <Dimension name="time" interval="PT10M">time</Dimension>
  <TileSettings autotile="true" maxtilesinimage="32" />
</Layer>
```

Tiles come in levels. Level 1 has the cells of the source grid. Each next level has cells that are twice as large:
level 2 holds one value for every 2 x 2 source cells, level 3 one for every 4 x 4. That value is the value of one of
these source cells, not an average.

- **Position queries** read the level 1 tile at the location, so the value is the value of the source cell. A time
  series reads one tile for each time step. The number of time steps is limited by `maxquerylimit`, as for a layer
  without tiles.
- **Cube queries without resolution parameters** read level 1. The grid and the values are the same as for the layer
  without tiles, both in EPSG:4326 and with `crs=native`.
- **Cube queries with resolution parameters** read the coarsest level with cells that are not larger than the
  requested cells. Each value is the value of a source cell inside the requested cell, but not always the cell at its
  centre. So with `crs=native`, a lower resolution can return the value of a neighbour of every n-th cell.
- **Trajectory queries** read the source data, not the tiles.

One grid reads at most `maxtilesinimage` tiles for each time step (default 16). When the bbox needs more tiles than
that, the first coarser level that fits is read instead, so the grid has no holes. Without resolution parameters in
EPSG:4326 the grid then gets the cell size of that level. With `crs=native` the grid keeps all its positions, and
neighbouring positions get the same value. Use a smaller bbox, or a higher `maxtilesinimage`, to get the source
resolution for a larger area. The number of time steps in the query does not change the level.

A bbox outside the data returns a grid without values, as for a layer without tiles.

## Trajectory queries

Use `/trajectory` on a collection or instance with a 2D WKT `LINESTRING`:

```text
/edr/collections/edr.mycollection/trajectory?coords=LINESTRING(4.7%2052.1,5.5%2052.5)&parameter-name=my_temperature&z=*
```

The response is a CoverageJSON Section with selected levels in `z` and
`[time, longitude, latitude]` tuples along the path. It returns native cell centres
and values without interpolation. Consecutive duplicate cells are suppressed;
later revisits remain. Omitted `z` selects all visible levels; hidden heights keep
their configured selection and are reported in `z`. Omitted `datetime` uses the
configured default, as for position. Without `parameter-name`, only parameters
with time and an explicitly typed vertical dimension are selected. Explicitly
requesting an unsuitable parameter returns HTTP 400. A path outside the grid
returns HTTP 404.

Supported: numeric parameters with time and a vertical dimension configured with `type="vertical"`,
on regular grids with matching one-dimensional axes across source files,
including rotated-pole grids. Each axis needs at least two cells; spatial
dimensions must be the final two variable dimensions. Layers requiring multiple
source variables or `orgname` renaming are unsupported.

Only `EPSG:4326` and CoverageJSON are supported. `resolution_x`, `resolution_y`,
`resolution-x` and `resolution-y` are rejected; rendering stride is ignored. Vertical coordinates must be finite
numbers. Failed trajectory data calls return HTTP 400.

The current fixed limits are:

- **1,000 input vertices:** coordinate pairs supplied in the `LINESTRING`.
- **2,000 path samples per layer:** crossed grid cells in path order, including
  later revisits. Consecutive duplicates do not count again.
- **1 million sample/dimension combinations per layer:** path samples multiplied
  by the number of selected time/level/member/other dimension combinations.
  For example, 500 samples × 20 times × 90 levels counts as 900,000.

The value limit applies separately to each parameter, not to the whole response.
The existing database `maxquerylimit` also restricts dimension selections, and
source files across all requested parameters must fit the file store's open-file
capacity. Complex projected paths can hit a separate subdivision limit.
