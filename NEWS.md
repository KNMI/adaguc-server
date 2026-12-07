**Version X.Y.Z**

- Release 10.3.0 is about EDR: cube queries with a chosen resolution on the native grid, faster and smaller cube responses, corrected CoverageJSON, EDR on tiled layers like satellite imagery, and a server that keeps answering while a large response is compressed. To come to this release:
  - [ ] [#887](https://github.com/KNMI/adaguc-server/pull/887) Brotli compression no longer holds up other requests and the fork server health check.
  - [ ] [#868](https://github.com/KNMI/adaguc-server/pull/868) EDR cube: `resolution-x`/`resolution-y` on the native grid, HTTP 400 for an invalid query parameter.
  - [ ] `edr-cube-followup`, on top of #868, no pull request yet: CoverageJSON fixes, `application/vnd.cov+json`, faster cube queries that read only the part of the grid they need, `ADAGUC_EDR_CUBE_MAX_CELLS` and `ADAGUC_CHUNK_CACHE_MB`.
  - [ ] `edr-tiled-satellite-imagery`, on top of #868, no pull request yet: EDR on layers with `TileSettings`.
  - [ ] Set the version to 10.3.0 in `adagucserverEC/Definitions.h` and the `Dockerfile`, and the version and date above.
- Fixed a large EDR cube holding up other requests: CoverageJSON conversion runs in separate processes (`ADAGUC_EDR_CONVERSION_PROCESSES`, default 2), Brotli compression on a thread.
- Fixed the CoverageJSON of EDR cube queries. See [Configure_EDR_service.md](doc/tutorials/Configure_EDR_service.md#coveragejson-of-cube-queries).
  - The unit of a parameter was always `unknown`; it is now the unit of the returned values.
  - For layers that share a variable, like wind speed in knots and in m/s, the values were returned under the name of another layer. The range and parameter now have the name of the requested `parameter-name`.
  - A layer with more than one variable, like wind components, gave an internal server error. It now gives a coverage for each variable, named `<parameter>.<variable>` as in position queries.
  - The vertical axis `z` had no reference system, which CoverageJSON requires. A coverage without a time axis no longer references `t`.
  - The `axisNames` of a range are now `t`, `z`, `y`, `x`, with `x` always last, as CoverageJSON recommends. Before, a cube with levels had `z` before `t`.
- Fixed EDR queries with a level written as a response gives it, like `z=10.0` for the level `10`: cube and trajectory gave HTTP 400, position HTTP 404. Numbers in `z` are now matched to the levels of the layer, also in lists (`z=10.0,20.0`) and ranges (`z=10.0/30.0`), for cube, position and trajectory queries.
- Breaking: CoverageJSON responses of EDR (cube, position, trajectory, locations) have `Content-Type: application/vnd.cov+json`, the media type of the OGC CoverageJSON standard, instead of `application/prs.coverage+json`. The `f` parameter accepts both.
- EDR cube responses are written with [orjson](https://github.com/ijl/orjson), a new Python dependency (in `requirements.txt`): the values go from the NetCDF data to JSON text without becoming Python numbers, so a cube of millions of values takes 40 to 50% less time. 32 bit values are written with the fewest digits that give the same 32 bit float.
- New optional `ADAGUC_CHUNK_CACHE_MB`: the NetCDF chunk cache size, for compressed files whose chunks span many levels or time steps. See [EnvironmentVariablesAndExitCodes.md](doc/EnvironmentVariablesAndExitCodes.md).
- Faster WMS GetMap for a part of the grid of a NetCDF file: only the part that the image shows is read, instead of the whole grid. The image is the same, to the pixel. A zoomed in image of a compressed file whose chunks hold all levels takes 0.07 s instead of 0.3 s. It applies to layers drawn with nearest neighbour, bilinear, shaded, contour, RGBA or hill shading; not to wind barbs, vectors and stippling, to layers with a data post processor other than a unit conversion, to a legend that stretches to the lowest and highest value of the data (unless the colours come from `ShadeInterval`s), nor to other file formats like KNMI HDF5. The log tells when a part is read (`Reading columns .. of the grid`).
- New `ADAGUC_EDR_CUBE_MAX_CELLS`: the largest number of values that an EDR cube query returns for one parameter (positions in x times positions in y, for every time step and level). A cube with more returns HTTP 413 with a message that explains the limit. Not set: no limit, as before. See [Configure_EDR_service.md](doc/tutorials/Configure_EDR_service.md#limit-on-the-size-of-a-cube). The EDR service passes the limit to adaguc-server as the new WCS GetCoverage parameter `MAXCELLS`, which refuses a NetCDF coverage with more cells before it reads data.
- Faster EDR cube queries with more than one parameter: parameters with the same grid, time steps and levels are asked for in one WCS request, which opens the files of a model once instead of once for every parameter. A sounding of 5 parameters, 90 levels and 22 time steps takes 0.7 s instead of 1.8 s.
- WCS GetCoverage as NetCDF with more than one coverage (`COVERAGE=a,b`) now also works for coverages with their own dimensions, like the levels of two parameters in dimensions with other names, and with other numbers of time steps or levels. Before, the request failed unless the coverages had the same dimensions.
- Faster WCS GetCoverage as NetCDF, and so EDR cube, for a part of the grid over many levels or time steps: the part is found once for each file, not for every level, and the projection of a file is worked out once. One parameter of that sounding takes 0.25 s instead of 0.34 s.
- Faster WCS GetCoverage as NetCDF, and so EDR cube, for a part of the grid of a NetCDF file: only that part of the file is read, instead of the whole grid for every time step and level. A cube of one cell with 90 levels, a sounding, takes 0.08 s instead of 17 s. See [Configure_EDR_service.md](doc/tutorials/Configure_EDR_service.md#soundings-position-or-cube) for position or cube queries for soundings.
- Smaller EDR cube responses: values are written with the digits the data has (`3.8`, not `3.8000000000000003`); 64 bit values are rounded to 12 significant digits.
- EDR on layers with `TileSettings`, like tiled satellite imagery, see [EDR on tiled layers](doc/tutorials/Configure_EDR_service.md#edr-on-tiled-layers-like-satellite-imagery):
  - Fixed EDR position queries and GetPointValue: they read the tile at x=0, y=0 of the projection instead of the tile at the location, and returned no value.
  - Fixed time series on a tiled layer (EDR position, GetPointValue and GetFeatureInfo over several time steps): they were cut off after `maxtilesinimage` time steps.
  - Fixed EDR cube queries and WCS GetCoverage over several time steps: the tiling level, and so the resolution of the data, depended on the number of time steps. With many time steps or a large bbox a part of the grid had no values. The level now follows from the requested resolution, and a coarser level is read when more than `maxtilesinimage` tiles are needed.
  - EDR cube queries and WCS GetCoverage without a resolution return the same grid as the layer without tiles. The resolution was that of the first tile that was read.
  - Fixed a crash of EDR cube queries and WCS GetCoverage for a bbox outside the tiles: they return a grid without values.
- Fixed a crash when creating tiles for a layer with a style that takes its minimum and maximum from the data, like `<Styles>auto</Styles>`.
- Tile creation no longer makes a row or column of empty tiles next to the grid, which happened for some grid sizes by rounding.
- EDR cube accepts `resolution-x`/`resolution-y` (number of positions); with `crs=native` they give every n-th native cell. `resolution_x`/`resolution_y` now also work with `crs=native`. See [Configure_EDR_service.md](doc/tutorials/Configure_EDR_service.md).
- Documented the grid of EDR cube queries, with figures and an example on a real grid: the default EPSG:4326 grid, `crs=native`, how `resolution-x`/`resolution-y` and `resolution_x`/`resolution_y` set which native cells are returned, and the differences from OGC API EDR 1.2. See [Configure_EDR_service.md](doc/tutorials/Configure_EDR_service.md#resolution-of-cube-queries).
- New tests for the examples of that documentation, through EDR, on a grid in which every cell holds its own cell number (`test_ogc_api_edr_cube_resolution.py`).
- EDR returns HTTP 400 instead of 422 for an invalid query parameter.

**Version 10.2.0 - 2026-12-07**

- KNMI HDF5 lightning (LGT) files are read as point data, with one point per lightning event (cloud to ground or cloud to cloud) and one layer per discharge variable, like `discharge1.event_type` and `discharge1.current`. The grids in these files (discharges per km²) are read by a layer with `<DataReader mode="grid">HDF5</DataReader>`. Autowms (`source=`) lists both. See [DataReader](/doc/configuration/DataReader.md) for how discharges become events, and the example dataset [LGT_NL25_LAM_05M](/data/config/datasets/LGT_NL25_LAM_05M.xml).
- Fixed the HDF5 reader for datasets with one or more than two dimensions (it read past the end of an array or read wrong values) and for variables that are not stored as float: as point data these were not drawn and gave `nodata` in GetFeatureInfo.
- Fixed requests without reprojection for fewer pixels than the data has cells (WCS, EDR cube with `crs=native`, zoomed out WMS): every pixel gets the source cell at its centre.
- Fixed WCS GetCoverage as NetCDF (and the EDR cube) with several time steps and levels: values could be at the wrong time and level, depending on the order of the dimensions in the file.
- Fixed WCS GetCoverage (and the EDR cube) for a bbox beyond 180 degrees east or west, or beyond the edge of the world in Mercator: that part had no values.
- Fixed tile creation with `optimizeextent="true"`: it crashed or wrote empty tiles.
- Fixed contour lines on flat data that is exactly a contour level (small dashes and loops), and missing contour lines for data without `_FillValue`.
- Faster WCS, EDR cube and WMS requests that need no reprojection.
- WCS GetCoverage with `WIDTH=1&HEIGHT=1` returns one cell.
- Reading a part of a grid, for tiles with `optimizeextent="true"`, no longer misses cells at the date line, at the edge of a satellite disk and for grids from 0 to 360 degrees.
- Added `aslayers="true"` for a Layer Dimension: the Layer is advertised as one layer per value of that dimension, for example one layer per model run. See [Dimension as layers](doc/configuration/Dimension.md#dimension-as-layers) ([#853](https://github.com/KNMI/adaguc-server/pull/853)).
- A Layer with a Dimension with `fixvalue` now only advertises the values of its other dimensions that occur in files matching the fixed value. Before, all values of the other dimensions were advertised.
- Fixed string valued dimensions stored as a fixed-length char array, for example `char risk_profile(risk_profile, string16)` as written by xarray ([#878](https://github.com/KNMI/adaguc-server/issues/878)). 

**Version 10.1.0 - 2026-11-25**

- Fixed packed data (`scale_factor`/`add_offset`) without a `_FillValue`: when one request read the same file more than once, for example WCS GetCoverage over several time steps or levels, or a GetMap animation, the value equal to `add_offset` was nodata from the second read on.
- Fixed GetFeatureInfo with `INFO_FORMAT=text/html` or `text/plain` over more than one time step (for example `time=start/end`) on gridded data: only the first time step had a value, the other steps showed `nodata`. JSON output was not affected.
- Fixed GetFeatureInfo and GetPointValue with `INFO_FORMAT=application/json`, and so EDR position queries, on packed data (`scale_factor`/`add_offset`) with a `_FillValue`: a cell with the fill value gave the unpacked fill value (for example `-999.9`) instead of `nodata`, or, with a unit conversion or Beaufort, a converted value. Text formats were not affected.
- Fixed GetFeatureInfo and GetPointValue with `INFO_FORMAT=application/json`, and so EDR position queries, on layers with more than one variable (without `convert_uv_components`): with enough time steps, the second variable could show values of the first one.

- Fixed EDR position, cube and trajectory queries refusing a `crs` given as a WKT of EPSG:4326 with a 400 `Unsupported crs`. GeoWeb sends the WKT that the collection advertises in `extent.spatial.crs` back as `crs`. Every WKT (1 or 2) that describes EPSG:4326 is now accepted, also when reformatted, like the WKT in `crs_details`. A WKT of another CRS still gives a 400. Trajectory now also accepts the other spellings of EPSG:4326 (`CRS84`, `OGC:CRS84` and the `opengis.net` URIs), like position and cube.
- Fixed the `self` link of the EDR landing page: it pointed to `/edr`, which gives a 404, and now points to `/edr/`.

**Version 10.0.0 - 2026-11-16**

- Breaking: GDAL is no longer a dependency. WCS GeoTIFF (`GTiff`) output is written with libtiff and libgeotiff, AAIGrid (`AAIGrid`) output directly, in the same layout as GDAL wrote them (data types, nodata, GDAL band/dataset metadata tags, georeferencing, CRS as EPSG code or as user defined projection). Building needs `libtiff-dev` and `libgeotiff-dev` (Homebrew: `libtiff libgeotiff`) instead of `libgdal-dev`. See [WCSFormat](/doc/configuration/WCSFormat.md).
  - `<WCSFormat driver="...">` supports `ADAGUCNetCDF`, `GTiff` and `AAIGrid`. A `WCSFormat` with any other GDAL driver now gives the error `driver "..." is not supported` on GetCoverage. The GDAL `NetCDF` driver name is written by the ADAGUC NetCDF writer (as `ADAGUCNetCDF`), so its output is CF NetCDF with the original variable names instead of GDAL's `Band1`.
  - The `options` attribute of `WCSFormat` (GDAL creation options) is ignored, with a warning in the log. GeoTIFF output is uncompressed, as with GDAL's default options, and uses BigTIFF above 4 GB of pixel data. WCS DescribeCoverage lists only the `WCSFormat`s that GetCoverage can write.
  - GeoTIFF: CRSs that GeoTIFF cannot describe (for example geostationary) are written as WKT in the `PCSCitationGeoKey`, as GDAL did; a rotated pole CRS is still written without CRS. CRS identifiers that PROJ does not know (like `EPSG:50001`) are now resolved with the configured `<Projection>` instead of failing.
  - AAIGrid: for integer data without nodata value the `NODATA_value` line is left out (GDAL wrote a platform dependent value).
  - WCS now always works, it no longer depends on compiling with `ADAGUC_USE_GDAL`.
- Fixed an uninitialized udunits unit in `CTime`, which could make the first time conversion of a request fail (seen as `NETCDF_DIM_time` `0` in the GeoTIFF band metadata).
- The FastAPI server now brotli compresses all content types except binary or already compressed ones, like images, NetCDF and `application/octet-stream`. Before, only a fixed list of content types was compressed, so for example CoverageJSON (`application/prs.coverage+json`), GeoJSON and `application/json; charset=utf-8` were not. Responses of these types cached in Redis by an older version are handled as not cached.
- New `STYLESHEET` parameter, disabled by default: enable it with environment variable `ADAGUC_STYLESHEET_ENABLE=TRUE`. Send a `<Style>` (and optional `<Legend>` elements) as XML in the query string. The style is used for the requested layer regardless of `STYLES`, for that request only. Responses to requests with a `STYLESHEET` are not cached in Redis.
- The FastAPI server (uvicorn) now accepts request lines plus headers up to 80 KB, so query strings up to 64 KB work. Before, a request whose first 16 KB arrived without the end of its headers was refused with 400.
- `STYLESHEET` can also be sent compressed and base64 encoded, which makes the URL 4 to 7 times shorter and passes firewalls that refuse XML: a value that does not start with `<` is decoded as base64url (or standard base64) and decompressed (raw deflate as `CompressionStream("deflate-raw")` makes it, zlib or gzip, at most 64 KB), then used like the XML. See [Send a custom style with STYLESHEET](doc/tutorials/Send_a_custom_style_with_STYLESHEET.md#10-compress-the-style).
- `adagucserver --lint` now also checks the values in configured `Style` and `Legend` elements with the `STYLESHEET` rules .
- Combined Cairoplotter and CDrawImage in one. Removed custom Freetype renderer.
- EDR position queries on layers that return several variables (for example `convert_uv_components`, which returns speed, direction and the wind components) now label each coverage with its own parameter id (`<layer>.<variable>`), unit and observed property. Previously all coverages used the layer name and the unit of the first variable, so wind direction was reported in `kts`. Layers that return a single variable are unchanged.
- Fixed a `baselayers.xml` in your own dataset directory clashing with the internal baselayers dataset of the Docker image. The internal dataset is now named `adaguc-internal-baselayers`.
- Reduced SQL queries when scanning dataset
- Support WMS titles with tokens like '. Fixes [509](https://github.com/KNMI/adaguc-server/issues/509)
- A scalar variable with standard_name `forecast_reference_time` is now advertised as `reference_time` dimension with units `ISO8601` and ISO8601 values, like a `reference_time` dimension. Before, GetCapabilities showed the units of the NetCDF variable, for example `seconds since 1970-01-01`. When the variable name does not end with `reference_time` (for example `frt`), its reference times are now also sorted by time, and 5 or more regularly spaced reference times are advertised as an interval (`start/end/PT6H`) instead of a list, as already happened for variables named `reference_time`. Layers scanned before are corrected automatically, there is no need to clear the `autoconfigure_dimensions` table.
- WCS DescribeCoverage now uses the `time` dimension as time axis, also when the layer has a `reference_time` dimension. Before, it used the last dimension with `ISO8601` units, which could be `reference_time`. Without a `time` dimension, it now uses the first `ISO8601` dimension that is not a reference time, instead of the last one. A layer whose only `ISO8601` dimension is `reference_time` now has no `temporalDomain` in DescribeCoverage.
- Time and reference time dimensions are now recognised by one shared rule (`utils/DimensionKind.h`). WCS DescribeCoverage no longer uses a `time` dimension without `ISO8601` units as time axis, and also skips dimensions that are a reference time by their NetCDF name or `type`. A `time` default relative to the reference time (like `default="forecast_reference_time+PT1H"`) now works with any reference time dimension whose name ends with `reference_time`.
- Hidden dimensions, like a single height level, no longer make GetMap use the short lived cache header. Fixes [803](https://github.com/KNMI/adaguc-server/issues/803)
- Fixed wind direction in GetFeatureInfo and EDR point queries for grid-relative wind (`uvcomponents`). The bounding box of the queried cell had X and Y swapped, so the rotation to true north was computed about two cells too far east. Directions and eastward/northward components can change by several degrees on coarse grids; speed is unchanged.
- Grid-relative wind (`uvcomponents`) is now rotated to true north with the angle at the grid point itself, where the value is defined and where barbs and vectors are drawn, measured in the tangent plane of the earth's surface. Previously the angle was taken at a cell corner over a full-cell step, which also added a spurious rotation of half a cell's arc (about 0.1 degree on a 0.25 degree lat/lon grid, where the correct rotation is 0). Barb, vector and direction output change by a few degrees on coarse grids; on fine grids the change is hardly visible.
- GetFeatureInfo finds the value in point data split over several files with the same time. Before, only the last file was used. Fixes [827](https://github.com/KNMI/adaguc-server/issues/827)
- Add /trajectory endpoint to EDR. Supports a 2D LINESTRING, returns a CoverageJSON section containing crossed native-grid values.
- Fixed packed data (`scale_factor`/`add_offset`) in WCS and EDR cube output: levels after the first were not scaled, and nodata in WCS NetCDF output was not recognized.
- Faster gzip responses (level 6 instead of 9). `Accept-Encoding` is parsed per coding: `br;q=1.0` now gets brotli, and a coding with `q=0` is not used.
- EDR cube requests accept `crs=native` to return the grid of the data itself, like a rotated pole grid, without resampling. The CRS is given as WKT in the `crs_details` of the collection, with the extent of the native grid (`bbox`, `cellsize` and `size` in native coordinates) to choose a bbox from. The default is still EPSG:4326. Position and trajectory requests refuse `crs=native`.
- The fork server ends each response with a marker before the exit status, so a response cut off by a fork server restart is detected instead of returned as incomplete data.
- The fork server is only restarted after three failed health checks in a row, so a single slow check does not end the requests in progress.
- Image comparison in the tests: `compareImage` has a `tolerance` (`exact`, the default, `geometry` or `antialiasing`) instead of `maxAllowedColorDifference`/`maxAllowedColorPercentage`, chosen by what the image contains (raster only, antialiased shapes, or text). It compares the alpha channel too, which the old comparison ignored for palette images, and the PNG/WebP encoding structure; `compareFileSizes` checks the compression. Image tests no longer compare PNG files byte for byte. A failing comparison writes a diff image. See [antialiasing-differences.md](/doc/developing/antialiasing-differences.md)
- Reduce all EDR response times and reduce python memory usage for cube call.
- EDR Cube query with multiple members and multiple times could select wrong values, this is now fixed. Fixes [#851](https://github.com/KNMI/adaguc-server/issues/851).
- Check metadata layer existence once per autosync run, instead of per layer
- Fixed missing rows at the south edge of a GetMap image when data with ascending latitudes (south to north) is drawn with bilinear interpolation or a shaded style in the CRS of the data. Depending on how the requested area lines up with the grid, up to a cell of data at the bottom of the image was left transparent. Data with descending latitudes was not affected.
- Fixed EDR collection metadata failing for a rotated pole `proj4_params` without `+o_lon_p` or `+lon_0` (like `+proj=ob_tran +o_proj=longlat +o_lat_p=35.0 +lon_0=-8.0`). PROJ uses 0 for both when they are left out, but pyproj's CF conversion stopped with a `KeyError`. The missing parameters are now added with value 0, and a CRS that pyproj cannot write as CF falls back to its plain WKT.

**Version 9.2.0 - 2026-10-28**

- `CImgWarpBilinear` is removed. The keywords `bilinear`, `shaded`, `contour`, `vector`, `barb` and `thin` still work: the generic warper emulates them. New configs use `RenderMethod` `generic`, see [Migrating deprecated RenderMethods to generic](/doc/tutorials/Migrating_deprecated_RenderMethods_to_generic.md). Test datasets and docs are migrated, with one style per name in GetCapabilities. Legacy output is pinned by `TestsForLegacyBilinearRender`.
- Fixed legacy `barb`/`vector`/`thin`-only styles painting the whole field under the symbols. They now draw only the symbols.
- Fixed a crash when drawing contour lines without a `WMS`/`ContourFont` configuration. Contour labels now use the same font lookup as legends, so a `ContourFont` in a dataset is honoured.
- Fixed triangle drawing issue: translucent colors were blended twice at the shared edges of grid cells. Pixels now belong to exactly one triangle.
- Drawing now goes through Cairo instead of a first-party rasterizer, so rendered pixels at shape edges can differ by a few color units depending on the installed cairo/pixman version - see [antialiasing-differences.md](/doc/developing/antialiasing-differences.md)
- Faster warping of large grids: quads are culled and rounded once, and tiny quads are skipped early.
- Fix default dimension selection for omitted dimensions. Previously, `default="min"` always selected the _maximum_ value. Defaults now honour `min` and `max` and select the value available for the selected dimensions. Fixes [#762](https://github.com/KNMI/adaguc-server/issues/762)
- Fallback to NetCDF version 4.9.0 because of https://github.com/KNMI/adaguc-server/issues/812
- New python library versions, bumped Pillow and brotli

**Version 9.1.0**

- Security fix: removed the WMS `SLD` parameter and the INSPIRE CSW metadata lookup, which let the server be made to issue outbound HTTP requests to arbitrary URLs (SSRF). `CHTTPTools`, `CSLD` and `CInspire` have been removed; the server no longer makes any outbound network calls on its own.
- Security fix: `AutoResource`'s `enableautoopendap` option (fetching an arbitrary external OPeNDAP/HTTP(S) URL via the `source=` parameter) is removed for the same SSRF reason. `source=` still works for local files via `enablelocalfile`.
- Security fix: dimension values (e.g. `TIME=`) are now escaped before being used in SQL queries, closing a SQL injection; the `JSONP=` callback parameter is now restricted to a safe identifier charset.
- Added a migration tutorial for deprecated `RenderMethod` keywords and keyword lists: [Migrating deprecated RenderMethods to generic](/doc/tutorials/Migrating_deprecated_RenderMethods_to_generic.md)
- `bash compile.sh --measuretime` (can be combined with `--debug`) now creates an executable that outputs detailed timing statistics in the logs
- Faster rendering with the generic renderer: the per-pixel draw callback is now a template parameter instead of a `std::function`, letting the compiler inline it into the pixel and triangle-fill loops. Speedup grows with image size and contour density - e.g. a 144 megapixel image with shaded contours renders about 8.5% faster. The output is unchanged.
- Faster WebP encoding: lossy output now imports as YUVA instead of ARGB, which is faster to encode
- Faster contour line calculation and triangle drawing in the generic data warper
- Fixed autowms path check failing when the configured data directory contains double slashes

**Version 9.0.2**

- Patch for incorrectly making an interval for the reference time dimension

**Version 9.0.1**

- Added fork server. See [fork-server.md](/doc/fork_server.md). Optional, can be enabled by setting `ADAGUC_FORK_ENABLE=TRUE`. Enabling this makes adaguc run a persistent fork server. This reduces process startup overhead, which improves performance.
- The default process timeout changed from max 300 seconds to 60 seconds. Configurable through `ADAGUC_MAX_PROC_TIMEOUT`.
- The default adaguc command timeout (e.g. --updatedb for scan tasks) timeout is still 300 seconds, but is now configurable through `ADAGUC_MAX_COMMAND_TIMEOUT`.
- getLayerMetadataAsJson now only queries the requested dataset name https://github.com/KNMI/adaguc-server/pull/783


**Version 8.4.0 - 2026-09-30**

* Upgrade debian 13 by @mgrunbauer in https://github.com/KNMI/adaguc-server/pull/773
* Avoid using new/delete for the config parser by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/772
* EDR now outputs trace timings header by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/781
* Fix BUG: Edr instances on model data with vertical levels returns wrong list of time values by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/780
* Optimized configuration parser by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/779
* Dockerfile caches dependencies, no constant re-install upon source changes by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/777

**Version 8.3.0 - 2026-09-18**

- Support showinlegend property in ShadeInterVal to filter out items for the GetLegendGraphic request: https://github.com/KNMI/adaguc-server/issues/754
- Removed CT::string class, and cleaned up codebase.
- Fix EDR hrefs by adding a missing slash. The Metoffice EDR tool can be used again: https://github.com/KNMI/adaguc-server/pull/757


**Version 8.2.0 - 2026-07-23**

* 652 feature request showing speed vectors on top of polygons based on geojson files by @belentorrente in https://github.com/KNMI/adaguc-server/pull/746
* Optimize getmetadata json, also add extra tracing to figure out where the bottleneck is by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/748


**Version 8.1.0 - 2026-07-17**

* Reduce CT::string by @mgrunbauer in https://github.com/KNMI/adaguc-server/pull/734
* 629 unable to remove decimal in continuous legend by @belentorrente in https://github.com/KNMI/adaguc-server/pull/733
* Changed CT::string to std::string for hclasses directory by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/737
* Do not mention port 443 icm protocol https by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/736
* Fix tiling bug in combination with  DataPostProc conversion. by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/740
* Improve point render speed by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/738
* Fix healthcheck by @ernstdevreede in https://github.com/KNMI/adaguc-server/pull/722


**Full Changelog**: https://github.com/KNMI/adaguc-server/compare/8.0.0...8.1.0

**Version 8.0.0 - 2026-07-07**

* Refactored makeIntervalFromTimeList by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/726
* Refactor cdbstore by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/728
* Use binary search for shadeinterval in bilinear interpolation by @mgrunbauer in https://github.com/KNMI/adaguc-server/pull/729
* Enforce WMS 1.3.0 inverted BBOX axis order for EPSG:32661 by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/731 - This can be a breaking change for clients. Note, EPSG:5041 has the same geographical coordinate system as EPSG:32661, but with BBOX order of X,Y,X,Y and can be used alternative to EPSG:32661.
* Update python libs, e.g. starlette from 1.1.0 to 1.3.1

**Version 7.3.2 - 2026-06-29**

- Fix #723 Do not use a query limit when populating metadata in combination with a reference time
- Refactor png writing code[ #721](https://github.com/KNMI/adaguc-server/issues/713)

**Version 7.3.1 - 2026-06-11**

- Patch correct projected transform of points from latlon

**Version 7.3.0 - 2026-06-04**

- Changed method of running behind a proxy. 
When EXTERNALADDRESS is unset, adaguc will determine its external address based on HTTP headers: normally from the Host header, but optionally from X-Forwarded-Host, X-Forwarderd-Proto, X-Forwarded-Prefix and X-Forwarded-Port. This is useful for running adaguc behind a proxy. If an environment variable named ADAGUC_TRUSTED_PROXIES exists, that defines which trusted proxies are allowed to specify these headers. The combined result of these headers is then used as OnlineResource in for example GetCapabilities to specify the service hostname. The trusted ADAGUC_TRUSTED_HOSTS environment variable defines which hosts are allowed in the OnlineResource, which is used in the GetCapabilities document and EDR endpoints.
- FeatureInterval now supports min/max attributes


**Version 7.2.2 - 2026-05-11**

- Fix for CVE_GHSA_mwgv_59vv_rp2m as found by Sebastian Alba Vives
- Update python packages
- More CT::string to std::string refactoring.

**Version 7.2.1 - 2026-05-04**

- Patch for GetLayerMetadata to work gracefully when a mix of ground level dimensions with different values are used

**Version 7.2.0 - 2026-04-17**

- GetLayerMetadata can now return results for specific forecast_reference_time, like: `http://localhost:8080/adagucserver?dataset=adaguc.tests.arcus_uwcw&&service=wms&version=1.3.0&request=getmetadata&format=application/json&dim_reference_time=2024-05-23T00:00:00Z&layer=air_temperature_hagl`
- Fixed [#614](https://github.com/KNMI/adaguc-server/issues/614) where generic renderer caused issues with linear transform
- Revert remove of user agent logging [#677](https://github.com/KNMI/adaguc-server/issues/677)
- CI/CD now runs with sanitize check
- Error handling is improved
- EDR: When selecting a specific instance (`/edr/collections/my_collection/instances/123` or `/edr/collections/my_collection`) in a dataset with multiple instances, adaguc returned an incorrect temporal extent. Adaguc now passes `dim_reference_time=...` to the metadata service, which now returns a corresponding time range. Fixes [#675](https://github.com/KNMI/adaguc-server/issues/675).
- EDR: Time and reftime were both calculated by looking at the first parameter in the dataset. Adaguc now checks all parameters of a dataset.
- EDR: When performing a position or cube query without selecting an instance (e.g. `/edr/collections/my_collection/position`), adaguc now returns the most recent instance.
- WMS GetFeatureInfo for timeseries now sorts properly when * is used for the time dimension
- Replaced CAIRO_LINE_JOIN_MITER with BEVEL for smoother line joins 
- Brotli encoding is now done only for certain Con'tent-Types.
- Add EPSG:5041 as a supported projection
- Upgraded to python 3.14

**Version 7.1.2 - 2026-03-30***

- Refactored dataobject and datasource properties - no heap data is owned anymore.
- Improved stability when tiling of satellite imagery 

**Version 7.1.1 - 2026-03-24**

- Fix symbol interval rendering

**Version 7.1.0 - 2026-03-24**

- If there are more Settings elements in dataset configurations, cleanup will still work. The first found Settings element is used.
- If the scan script is used with the `-xf` option, the scan script will delete the given file if it is not associated with any dataset. It will exit with code SCAN_EXITCODE_FILENOMATCH_ISDELETED=68.
- Added linting option via `-c` to the scan script, this allows to lint adaguc dataset XML files.

**Version 7.0.0 - 2026-03-23**

- Renamed organization to knmiadaguc.

**Version 6.8.0 - 2026-03-18**

- Fixed satcomp png tiling and added test
- Redis upgraded to version 7

**Version 6.7.0 - 2026-03-11**

- Refactored datamodel and use std::string and structs where possible
- Moved code from header files to cpp files
- Made it clear that some methods throw exceptions, suffix of these methods is Throws.
- Support timeseries for DestineE Floodmind  model

**Version 6.6.0 - 2026-02-27**

- Refactored datapostprocessors to handle windspeed conversions better.

**Version 6.5.0 - 2026-03-02**

- It is possible to display text values from a geojson where the feature has a nan value

**Version 6.4.0 - 2026-02-13**

- Added stride option to solt to make it render faster

**Version 6.3.0 - 2026-01-28**

- Removed support for gd renderer
- Removed support for image/gif and animations
- Removed support for cascading layers.
- CT::string now uses std::string as internals.
- pointsfromgrid can now also be used to plot text values on windspeed and winddirection components
- Striding x/y was swapped: fixes https://github.com/KNMI/adaguc-server/issues/602
- Adaguc crashes if you select a parameter that doesn't exist. Now skips this parameter: Fixes https://github.com/KNMI/adaguc-server/issues/603
- Refactored adagucserver.cpp file and added equalsIgnoreCase method.
- Added `add_dataobject` datapostproc, creates a data object (variable) with a given value. Can be used to draw vectors with only a direction component. A tutorial can be found [here](/doc/tutorials/Styling_of_vector_with_rotation_and_add_dataobject_datapostproc.md).
- Scantask now exits with status codes indicating if files are recognized by the datasets or if there are scan errors.
- Create tiles now makes use of caching to improve tile generation speed.

**Version 6.2.0 - 2026-01-12**

- Move from postgres 13 to 17.

**Version 6.1.1 - 2026-01-07**

- Include style now works in combination with vectors (WIK request)

**Version 6.1.0 - 2025-11-28**

- Polyline renderer can now render filled polygons and overlay them using alpha transparency and rendermethod `polygon`.

**Version 6.0.0 - 2025-11-18**

- Implemented generic image warper, available via RenderMethod 'generic'. This warper uses the already existing generic data warper and combines functionality of the nearest and bilinear renderer.
- If no RenderMethod is given in the Style configuration, 'generic' is used by default
- Styles can be included into each other via the `IncludeStyle` option: See example at [adaguc.tests.ahn_utrechtse_heuvelrug_500m.xml](./data/config/datasets/adaguc.tests.ahn_utrechtse_heuvelrug_500m.xml)
- The WCS server now handles swapped x/y dimension axes properly.
- Data postprocessor convert_uv_components (isVectorLike) is not added by default anymore.

**Version 5.0.1 - 2025-11-05**

***Support to configure windbarbs and points with graphical stylings for specific values like windspeeds***

- Vectors and Points now support different styling options per value, e.g. colored windbarbs for specific values. See: [Vector.md](/doc/configuration/Vector.md) and [Point.md](/doc/configuration/Point.md).
- If a `Point` is configured in the style, Points will be rendered regardless of rendermethod. If you only want to draw points (without underlying grid), you can still use the rendermethod point and select the `stylename/point` style.
- Added datapostproc `pointsfromgrid`, which can select variables from a grid and draw as points. Can be used to draw windbarbs or temperature values on the grid cells. See [DataPostProc.md](/doc/configuration/DataPostProc.md)
- To draw point data and vector data, you need to have at least one `<Point>` or `<Vector>` element in your style configuration. The `<RenderMethod>` needed to contain the string “vector” or “point”, in addition to a `<Point>` or `<Vector>` element in your style configuration. This is still supported but deprecated.
- Thinning can be enabled by adding a `<Thinning>` element, see [Thinning.md](/doc/configuration/Thinning.md). The rendermethod element does not need to contain the string `thin` anymore.
- Refactored point and vector rendering.
- Adaguc does not draw points on a virtual grid anymore.
- Upgraded from C++11 to C++17


**Version 4.3.7 - 2025-10-29**

- Scan and clean only layers which match given files
- Updated python packages
- Removed unused document cache
- Tiles are now checked if they are already on the filesystem and otherwise re-generated
- Tiles are first written to a temporary file and then moved to its final destination.
- Single file scans are killed after 4minutes.

**Version 4.3.6 - 2025-10-28**

- PATCH revert replacing all spaces with underscores in dimension values.

**Version 4.3.5 - 2025-10-27**

- Making tiles does not cause memory violations

**Version 4.3.4 - 2025-10-16**

- Files cleaned with CleanFiles will now not be used to make pyramid tiles.

**Version 4.3.3 - 2025-10-08**

- Disable FastAPI redirect on url's ending with `/`, as this exposes internal Adaguc hostname
- Support PASCAL probabilities NetCDF files with many dimensions

**Version 4.3.2 - 2025-09-15**

- Add trace timings to getmetadata
- The EDR /locations/ call is now implemented by internally handling a /position call for the coordinates of the requested location.
- If an unknown location ID is used (not configured in data/resources/locations/global_edr_locations.geosjon), the /locations/ID call returns a 404.

**Version 4.3.0 - 2025-09-10**

- Dimension querying is now exact, nearest rounding is not supported anymore.

**Version 4.2.3 - 2025-09-09**

- Fix bug BUG ADAGUC does not clean tables properly when used with files with multiple variables [#498](https://github.com/KNMI/adaguc-server/issues/498)
- Optimize queries with between

**Version 4.2.0 - 2025-09-04**

- AutoWMS is now async and does not block other requests
- FIX bug ADAGUC makes invalid postgresql queries when no tilinglevel is provided [#496](https://github.com/KNMI/adaguc-server/issues/496)
- Added support for azimuthal_equidistant projection
- Fixed argument names in jacobian U/V transformation code
- Upgrade fastapi and starlette to latest

**Version 4.1.0 - 2025-07-16**

- Revived the tiling functionality of adaguc-server to improve performance on huge high resolution MTG satellite imagery. The tiling functionality is simplified and is now easier to use. It is now possible to let the filescanner create tiles. See [TileSettings.md](doc/configuration/TileSettings.md) for details.
- Removed sqlite dependencies and code.
- Refactored database Store class

**Version 4.0.2 - 2025-07-15**

- Really send data to DB every 50 updates during scanning

**Version 4.0.1 - 2025-07-14**

- Small refactor of EDR locations code
- Sort file in alphabetical order (which normally corresponds to time order) when scanning files

**Version 4.0.0 - 2025-07-01**

- **Breaking change: added script (Docker/start_autosync.sh) to autosync layermetadata store. Docker compose starts related container @maartenplieger in https://github.com/KNMI/adaguc-server/pull/476**
- Prevent invalid characters for filenames in tests by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/466
- Made filenames for volscan and wms tests unique by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/468
- Fix for memleak when using variable rename (and two other small ones) by @lukas-phaf in https://github.com/KNMI/adaguc-server/pull/470
- Update dependabot/pip/urllib3-2.5.0 by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/474
- Point text outline by @loescornelis in https://github.com/KNMI/adaguc-server/pull/471
- Added trace option which outputs into response header. by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/469
- Updated readme by @loescornelis in https://github.com/KNMI/adaguc-server/pull/472
- Added test for jacobian transformations by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/475
- Refactored generic data warper by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/467
- Slightly clean up X-macro magic by @lukas-phaf in https://github.com/KNMI/adaguc-server/pull/480
- Added support for projection EPSG:3035 by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/481
- More edr locations by @ernstdevreede in https://github.com/KNMI/adaguc-server/pull/483
- Added tests for multiple dini points for jacobian transformation by @maartenplieger in https://github.com/KNMI/adaguc-server/pull/482
- Number alignment and other legend improvements by @belentorrente in https://github.com/KNMI/adaguc-server/pull/477

**Version 3.1.1. 2025-06-05**

- Fix occasional time and reftime dependency issues

**Version 3.1.0. 2025-06-02**

- The calculation and rendering of windbarbs is now handled differently. The computation of grid-relative x/y wind components is now handled via a datapostprocessor, named `convert_uv_components`. Use `<DataPostProc algorithm="convert_uv_components"/>`
- The jacobian transformation code is refactored, see [CImgRenderFieldVectors.md](adagucserverEC/CImgRenderFieldVectors.cpp)
- Wind direction and wind speed based on a vector component are now advertised in the GetFeatureInfo request. In addition the numbers are now displayed with a precision of two digits.
- A new processor named `filter_dataobjects` is added
- A new processor named `metadata_variable` is added
- DataPostProcessors can now also be configured via the style. This could be used to make different style with different units. Like windspeed in kts or m/s.
- StatusFlag class is refactored to a struct, and is no longer a pointer in the StatusFlagList vector
- The json version of GetFeatureInfo now outputs multiple variables and has an additional property called layername.
- GetFeatureInfo response via application/html as shown in adaguc-viewer and geoweb now outputs the 6 different components for vectors when the `convert_uv_components` processor is used.
- see [DataPostProc.md](doc/configuration/DataPostProc.md) for details

**Version 3.0.4. 2025-06-03**

- Fixed the (slightly) incorrect formatting of the model data time range for EDR.
  Test is adapted.
- A print statement was removed.

**Version 3.0.3. 2025-05-14**

- Fixed bug where a multidimensional dataset with a configured `DataBaseTable` could not get queried

**Version 3.0.2. 2025-04-17**

- Fixed bug where dbz to rr postprocessor did not handle doubles well

**Version 3.0.1. 2025-04-11**

- Fixed bug where windspeed was not calculated according to u and v components when using style barbshaded or vectorshaded

**Version 3.0.0. 2025-04-07**

- EDR: /cube call (based on WCS)
- EDR: /instances call using reference times
- EDR: support for vertical dimensions (z in EDR requests) for model_levels, pressure_levels etc
- EDR: support for custom dimensions [using custom: namespace] for example for percentile classes or ensemble members
- EDR: By default EDR is now enabled for all datasets and layers. EDR support can be switched on or off for a dataset or for a layer. Setting `enable_edr="false"` to a dataset's `<Settings>` element disables EDR for a dataset. Using `` in a layer's `<Layer>` element disables EDR for that layer. Using enable_edr="true" in a `<Layer>` element forces enabling EDR for a single layer, even if it is disabled in the dataset `<Settings>` element.
- EDR: getMetadata request output has been extended with a few attributes for EDR support
- EDR: uses getMetadata request which reads from database for increased performance as no dataset configuration needs to be read. the. This should make response times of EDR calls faster.
- EDR: now support requests for generating soundings, ensemble plots (percentiles or plumes), time series, returning a CoverageCollection with multiple Coverages or a single Coverage in case of a single result.
- EDR: dimensions can be configured to be `hidden` with the attribute `hidden="true"` in the `<Dimension>` element. These dimensions will be marked as hidden in getMetadata output and do not have to be specified for EDR requests like `/cube` or `/position`. Hidden dimensions do not appear in EDR output. Hidden dimensions are useful when layers have a single value dimension (like a single height).
- EDR: dimensions can by typed in the configuration by specifying the `dim_type` attribute of the `<Dimension>` elements. The type can be `time`, `reference_time`, `vertical` or `custom`. Vertical dimensions end up as z in EDR. A layer can have a single custom dimension, for example for ensemble member.
- See docs: https://github.com/KNMI/adaguc-server/blob/master/doc/configuration/EDRConfiguration/EDR.md

**Version 2.32.0 2025-03-31**

- Added odim hdf5 volume data support, as extension to existing knmi hdf5 volume data support.

**Version 2.31.3 2025-03-24**

- Fix units in legend for toknots data post processor

**Version 2.31.2 2025-03-19**

- Add debugging config for vscode (launch.json)

**Version 2.31.1 2025-03-19**

- Fix tests for convert h5 volscan not working for psql

**Version 2.31.0 2025-03-19**

- Refactored scan scripts

**Version 2.30.1 2025-03-19**

- A request which results in exceeding the `maxquerylimit` (default=512) will now return HTTP 422

**Version 2.30.0 2025-03-18**

- Improve knmi hdf5 volume scan support, so that more files and variables are supported and projection is more accurate

**Version 2.29.6 2025-03-17**

- Sorting function for timeseries now works without causing intermittent crashes

**Version 2.29.5 2025-02-14**

- Timeseries are now sorted properly by key.

**Version 2.29.2 2024-12-23**

- Fixed issue with irregular grids for SSS SMOS L4 OI - LOPS-v2021 and Global Ocean - Coriolis Observation Re-Analysis CORA5.2. Added test (Issue #316)

**Version 2.29.1 2024-12-23**

- Default value for time dimension can now be based on default value of reference_time dimension (Issue #403)

**Version 2.29.0 2024-11-11**

- Adds support for grids where the data cells are defined by lat_bnds and lon_bnds parameters describing the cell bounds.

**Version 2.28.5 2024-11-04**

- Added Solar Terminator post-processor to use in combination with LiveUpdate layer type.

**Version 2.28.4 2024-11-12**

- Fix bug where autofinddataset would not use Layer configurations which do not have a type configured

**Version 2.28.3 2024-10-24**

- Fix bug where directory reader could not figure out the file type (opendir ent->d_type == DT_UNKNOWN)

**Version 2.28.2 2024-10-23**

- Fix bug which caused sheduled metadata updates to only work intermittently.

**Version 2.28.1 2024-10-11**

- Windbarbs on modelfields can now display the windspeed in kts as text when rendertextforvectors in RenderSettings is set to true.

**Version 2.28.0 2024-09-11**

- Metadata for layer items like variables, projections, dimensions and styles are now stored in a database table called `layermetadata`. This can be disabled via the `enablemetadatacache` property in [Settings](doc/configuration/Settings.md).

**Version 2.27.0 2024-09-02**

- PostgreSQL query from `getFilesAndIndicesForDimensions` has been rewritten, which fixes https://github.com/KNMI/adaguc-server/issues/341.
- Optimized existing PostgreSQL queries and reduced number of PostgreSQL queries in general. This results in better performance, the benchmark tool runs 9% faster.

**Version 2.26.0 2024-07-12**

- Added EDR cube call for gridded datsets to ADAGUC.

**Version 2.25.0 2024-07-11**

- Fixed issue in EDR position / timeseries functionality via WMS GetFeatureInfo on multidimensional data when selecting multiple elevations at the same time. Added testcases for testing timeseries.

**Version 2.24.0 2024-07-09**

- Fixed occasional 404's in GetCapabilities: Statuscode is now kept to 200 for GetCapabilities and the corresponding error message for the specific layer is embedded in the document

**Version 2.23.0 2024-06-07**

- DataPostProcessor `windspeed_knots_to_ms` was added to convert knots to meters per second, use `<DataPostProc algorithm="windspeed_knots_to_ms"/>`
- TimeSeries fetching with GetFeatureInfo now support multimodel ensembles
- DataPostProcessor has been refactored

**Version 2.22.0 2024-05-22**

- EDR: Parameters can now be detailed with metadata like standard_names and units: https://github.com/KNMI/adaguc-server/issues/359.
- See [Configure_EDR_service](doc/tutorials/Configure_EDR_service.md) for details.

**Version 2.21.3 2024-04-26**

- Fixed intermittent issue with ODIM reader being enabled/disabled for hdf files

**Version 2.21.2 2024-04-26**

- When using docker compose the Redis container now automatically starts when system restarts

**Version 2.21.1 2024-04-10**

- Support INT64 in CDFDataWriter

**Version 2.21.0 2024-03-14**

- Added support for Redis caching. Redis caching can be enabled by providing a Redis service via the ADAGUC_REDIS environment and configuring caching settings for a dataset in the [Settings](doc/configuration/Settings.md) element.
- Improved speed of EDR service and added support to cache EDR calls
- Various performance improvements

**Version 2.20.2 2024-02-28**

- Removed locking mechanism

**Version 2.20.1 2024-02-20**

- Fixed sometimes failing detection of irregular grids

**Version 2.20.0 2024-02-15**

- Data postprocessor to calculate WFP is added

**Version 2.19.0 2024-02-14**

- Support Irregular grids based on 1D lat/lon variables
- Support Irregular grids based on 2D lat/lon variables

**Version 2.18.0 2024-02-14**

- Support live update layer, displays a GetMap image with the current time per second for the last hour.

**Version 2.17.0 2024-02-14**

- Colors in GetMap images now matches exactly the colors configured in the legend and style in png32 mode
- CSV reader is more flexible
- Sub configuration files (via include) can now substitute variables as well

**Version 2.15.1 2024-01-22**

- Support time/height profile data from https://dataplatform.knmi.nl/dataset/ceilonet-chm15k-backsct-la1-t12s-v1-0

**Version 2.15.0 2024-01-29**

- PostgreSQL queries have been optimized

**Version 2.14.3 2024-01-19**

- Opendap services are accessible again in the Layer configuration: https://github.com/KNMI/adaguc-server/issues/315

**Version 2.14.2 2024-01-15**

- Fix issue where the wrong dimension was forced to a value
- Add Cache-Control header to WCS requests (DescribeCoverage and GetCoverage)
- Fix Cache-control when dimensions are forced to a value
- Make AAIGRID comparison looser (ignore whitespace)
- Add unit test for Cache-Control headers for WCS AAIGRID format

**Version 2.14.1 2023-12-08**

- Set keep-alive (to support running behind proxy/load balancer)

**Version 2.14.0 2023-11-23**

- EDR support (position endpoint only), see [EDRConfiguration](doc/configuration/EDRConfiguration/EDR.md)

**Version 2.13.9 2023-11-01**

- Cache-Control header can be configured via the Settings item

**Version 2.13.8 2023-11-01**

- Fixed issue #311, dimension units are now propagated from the Layer configuration to the GetCapabilities

**Version 2.13.7 2023-10-27**

- PNG files can now also contain a reference_time text tag
- Finnish national projection (EPSG:3067)

**Version 2.13.6 2023-10-06**

- Restored access log to original format (was broken since move to FastAPI)

**Version 2.13.5 2023-10-05**

- KNMI HDF5 dual-pol data now picks scans 15, 16, 6,
  14, 5, 13, 4, 12, 3
- KNMI HDF5 dual-pol now derives ZDR as Z-Zv

**Version 2.13.4 2023-10-04**

- Improved Dockerfile multistage build leading to smaller images
- Updated Python package versions

**Version 2.13.3 2023-09-28**

- Reverted outline barbs, added outline option for point barbs

**Version 2.13.2 2023-09-25**

- Fixed a bug in autofinddataset option

**Version 2.13.0 2023-09-20**

- The script adaguc-server-addfile.sh is now able to find for a given file the corresponding dataset via the commandline option autofinddataset
- Cleaning of model data is now done based on the forecast_reference_time dimension

**Version 2.12.0 2023-08-24**

- Support for DataPostProcessor Operator, to add, substract, multiply or divide layers
- Dimensions can now be fixed and hidden, to make layers representing a single elevation based on a variable with multiple elevations
- Support to substract two elevations from the same variable

**Version 2.11.4 2023-09-06**

- Cleanup is now always triggered when a file is scanned.

**Version 2.11.3 2023-09-05**

- Less logging and robuster scanner

**Version 2.11.2 2023-08-21**

- Hot fix: Accidently removed necessary python dependencies in Docker build

**Version 2.11.1 2023-08-21**

- Avoid double logging
- Timeout to prevent endless running of processes
- Fix encoded proj4_params issue https://github.com/KNMI/adaguc-server/issues/279

**Version 2.11.0 2023-08-17**

- Update Docker base image to Python 3.10 based on Debian 12 ("bookworm")

**Version 2.10.5 2023-06-02**

- Contourlines can have dashes
- Contour text can have an outline
- Windbarbs have a white outline

**Version 2.10.4 2023-06-01**

- Fix: Racmo datasets with rotated_pole projection does work again

**Version 2.10.3 2023-05-17**

- Fix: Empty CRS was advertised in case of point data

**Version 2.10.2 2023-05-17**

- Fix: Geos projection without sweep working again

**Version 2.10.1 2023-05-12**

- Added Strict-Transport-Security, X-Content-Type-Options and Content-Security-Policy headers when running over https

**Version 2.10.0 2023-05-10**

- Use the new API of the PROJ library, because the old one is deprecated and removed from PROJ version 8 and up.
  Adaguc now requires at least version 6 of the PROJ library.
  This should simplify installing on recent version of Ubuntu.

**Version 2.9.0 2023-04-20**

- Using fastapi as server

**Version 2.8.7 2023-04-19**

- GeoJSON with labels can now be displayed. See [FeatureInterval](doc/configuration/FeatureInterval.md) for details

**Version 2.8.6 2023-03-23**

- Added a configuration option to limit the number of deletions done at once, configurable with `cleanupsystemlimit="5"` in [Settings](doc/configuration/Settings.md).
- Added a configuration option to start a dryrun of cleanup, explaining which files would be deleted (but not actually deleting them), configurable with `enablecleanupsystem="dryrun"` in [Settings](doc/configuration/Settings.md)
- Added the option to replace custom variables in the dataset configuration using the [Environment](doc/configuration/Environment.md) keyword. These will get the value from the environment. This has been added to make it possible to let dev branches have a shorter retentionperiod and the main branch a longer retentionperiod.
- See complete dataset example in [data/config/datasets/adaguc.tests.cleandb-step2.xml](data/config/datasets/adaguc.tests.cleandb-step2.xml)

**Version 2.8.5 2023-03-15**

- Add parameter Unit of Measurement to DescribeCoverage output

**Version 2.8.4 2023-03-08**

- Nearest neighbour rendering can now be done with discrete classes using ShadeInterval and renderhint="discreteclasses"
- Hex colors now work with both uppercase and lowercase hex digits
- Legend is now not mandatory in a Style definition
- Drawfunction is refactored and de-duplicated, less double code.
- A buffer overflow issue with shadeintervals rendering has been solved (adagucserverEC/CImgWarpNearestNeighbour.h, 222)

**Version 2.8.3 2023-02-15**

- Build docker image for arm64 architecture (e.g. Mac M1)

**Version 2.8.2 2023-01-10**

- WebP quality is now configurable via WMSFormat and WMS Format (use format=image/webp;90)
- PNG can now read more image types (PNG color_type=6)

**Version 2.8.1 2022-12-24**

- Using debian as base docker image

**Version 2.8.0 2022-12-23**

- Support for building Adaguc on Mac M1 architecture (arm64)

**Version 2.7.13 2022-12-20**

- Support for HDF5 ODIM files containing one dataset with lat/lon and time.

**Version 2.7.12 2022-12-19**

- Rolling archives are now possible by setting the retentionperiod in the FilePath setting of the layer configuration

**Version 2.7.11 2022-12-15**

- The Docker/adaguc-server-addfile.sh script does now exit with statuscode 1 if the adding of a file failed.

**Version 2.7.10 2022-11-11**

- Web Coverage Service can determine width and height or resx or resy parameters on its own

**Version 2.7.9 2022-09-22**

- GeoJSON reader now supports multiple dataobjects, useful for styling earthquake files with age and magnitude variables.

**Version 2.7.8 2022-09-21**

- Updated documentation

**Version 2.7.7 2022-09-19**

- Added OGCAPI support
- Added RADAR volume scan support
- GeoJSON reader now supports featuretype Point.

**Version 2.7.6 2022-07-12**

- Fix: Legend with a logaritmic scale do work again.

**Version 2.7.5 2022-07-11**

- Implemented quantize for time on ingest too (for rounding product times up/down to values spaced with fixed intervals)

**Version 2.7.4 2022-07-06**

- Continuous Legend graphic supports inverted min and max

**Version 2.7.3 2022-04-13**

- Legend graphic code splitted and refactored

**Version 2.7.2 2022-04-06**

- Points can now be rendered with customizable and scalable symbols

**Version 2.7.0 2022-04-04**

- The time dimension for a layer in a GetCapabilities document can now be set based on the modification time of the file by configuring a dimension using: `<Dimension default="filetimedate">time</Dimension>`

**Version 2.6.9 2022-03-17**

- Support for pointstyle radiusandvalue, to display earthquakes with a disc depending on magnitude and color depending on age.

**Version 2.6.8 2022-02-07**

- Adding GitHub workflow to push automatically to dockerhub

**Version 2.6.7 2022-01-20**

- Support for KNMI HDF5 echotops files (see data/datasets/test/RAD_NL25_ETH_NA_202004301315.h5). When such a file is used, a virtual variable with name "echotops" is available.

**Version 2.6.6 2021-12-31**

- Formatted code with clang-formatter and resolved all warnings.

**Version 2.6.5 2021-12-23**

- Rendermethod `hillshaded` and `generic` has been added. Demo will follow.

**Version 2.6.4 2021-12-23**

- Tiling system has been refactored and has an extra option called autotile="true". This allows to generating tiles during file scanning with updatedb.

**Version 2.6.3 2021-11-30**

- HDF reader now reads variable length string attributes. These are usually written with h5py, using type H5T_C_S1.

**Version 2.6.2 2021-11-22**

- Adjusted logging format, differentiating between acces log and application log.
  Version 2.6.1 2021-11-09
- CSV reader now detects floats, ints and strings properly with RegExp (thanks EduardoCastanho)

**Version 2.6.0 2021-11-01**

- Moving to a python wrapper to run adaguc-server. For development with flask, for production with gunicorn.

**Version 2.5.15 2021-09-22**

- The /data folder can now completely be mounted from another filesystem, all adaguc internal folders have moved to /adaguc.

**Version 2.5.14 2021-09-17**

- WCS GetCoverage with Native parameters now returns data
- PNG reader can extraxt bbox, time and crs from png text metadata properties

**Version 2.5.13 2021-07-22**

- Extended logging options:
  - ADAGUC_ENABLELOGBUFFER=FALSE: unbuffered output, gives realtime logging. Unbuffered output can cause a slower service
  - ADAGUC_ENABLELOGBUFFER=TRUE: buffered logging
  - ADAGUC_ENABLELOGBUFFER=DISABLELOGGING: no logging at all

**Version 2.5.11 2021-05-12**

- Correct rendering of IPCC data on North and South pole projections

**Version 2.5.9 2021-05-11**

- Added tests for custom projection of Robinson, EPSG:3411 and EPSG:3413 for handling correct visualization of CMIP6 data for IPCC atlas by Predictia and Unican

**Version 2.5.8 2021-04-07**

- Debug logging can be switched off from a dataset configuration

**Version 2.5.7 2021-04-07**

- Contourlines can now be rendered without text

**Version 2.5.4 2020-11-27**

- Improved drawing of contourlines for new climate normal maps.

**Version 2.5.3 2020-11-18**

- More resilient reading of KNMI HDF5 files

**Version 2.5.2 2020-11-13**

- Support to run Adaguc-server from python3.

**Version 2.5.1 2020-11-13**

- Support for 32 contourline definitions (previously 8)

**Version 2.5.0 2020-11-13**

- Support CMAKE

**Version 2.4.2 2020-11-09**

- Support for Python 3

**Version 2.2.5 2019-10-18**

- Update db with specified path will now also use the filter specified in the layer.

**Version 2.2.4 2019-09-25**

- AdditionalLayer functionality is Fixed (https://dev.knmi.nl/projects/adagucserver/wiki/AdditionalLayer)

**Version 2.2.3 2019-09-24**

- The CDF Data model supports more NCML features to support DLR-PA VADUGS files out of the box. In addition it is possible to add a time dimension using NCML. Its value can be created from a global attribute using the timeValueFromGlobalAttribute.
- Anydump has the commandline option -ncml to dump with the specified NCML file

**Version 2.2.2 2019-09-10**

- Updatedb supports the --path parameter to scan files specified by an absolute path

**Version 2.2.1 2019-08-27**

- adaguc-server has a new feature called getmetadata. It can dump a NetCDF file via the source parameter and return a json document containing the NetCDF metadata
- Example: <adaguc host>/wms?source=<URLEncoded opendapURL>&service=metdata&request=getmetadata
- adaguc-server supports reading PNG files accompanied by a info file, functional tests are added to demonstrate.

**Version 2.2.0 2019-06-27**

- adaguc-server docker compose uses decoupled postgres, started as separate container
- logfiles are embedded in adaguc-services, single stream of logging
- Improved support for curvilinear grids
- Support for NC_INT64 and NC_UINT64 data types

**Version 2.1.0 2019-04-04**

- Use of new adaguc-services framework version 1.2.0 (Spring boot 2.0)

**Version 2.0.38 2019-03-28**

- CSV reader with support for time and reference time dimensions added
- GeoJSON supports time
- Fixed bug in CRequests causing segmentation fault
- Fixed bug in Tracer which started to write to a closed logfile

**Version 2.0.37 2018-08-29**

- OpenDAP server can now output JSON if header "Content-Type: application/json" is set

**Version 2.0.36 2018-08-29**

- OpenDAP server is now compatible with jsdap JavaScript client

**Version 2.0.35 2018-08-24**

- CTime has now a singleton keeper for reducing CTime intialization times

**Version 2.0.34 2018-07-24**

- Adaguc has ability to generate a report about the files to indicate what choices are made for visualisation and projection

**Version 2.0.33 2018-06-06**

- Dockerfile is now using a multistage build resulting in smaller docker images

**Version 2.0.32 2018-01-22**

- Polylines smaller then 1 px can now be rendered.
- OpenDAPServer is now compatible with Java NetCDF library
- OpenDAPServer tests and polyline tests added

**Version 2.0.31 2017-10-23**

- When using ?DATASET=<yourdateset> configurations the autoscan is now not started, this should be done by you.
- Support for NOAA GOES NetCDF files
- Bug fixing in reading dimensions with scale and offset applied

**Version 2.0.29 2017-10-23**

- Striding of gridfields can now be controlled with attribute striding in RenderSettings (e.g. <Style><RenderSettings striding="4"/></Style>)

**Version 2.0.28 2017-09-10**

- Added 8 functional tests
- Added postgres index on dimension column
- Query limit can now be configured: <DataBase maxquerylimit="1000"/>

**Version 2.0.27 2017-08-16**

- Dimensions without a dimension variable now get an automatically assigned dimension variable, values start with 1 and are increased onwards.
- Initial PNG support with initial slippy map support added

**Version 2.0.26 2017-07-31**

- Added support for LSA SAF hdf5 files for MeteoRomania

**Version 2.0.25 2017-07-28**

- Tilecreation speed is optimized. When optimizeextent is set to true in TileSettings, only the partial area from the big netcdf file is read into memory and used for warping and tilecreation
- The bottom, left, right and top parameters in TileSettings are now optional, when left out they will be automatically detected based on the input file. This simplifies TileSettings if only one input file is needed as input.

**Version 2.0.24 2017-07-28**

- Updatedb has a new flag called --recreate. This drops the filetables and will recreate the them
- Updatedb now synchronizes scanned files with the database per 50 scanned files.

**Version 2.0.23 2017-08-01**

- TileSettings has an extra configuration attribute called "optimizeextent" for optimizing reading small chunks from big grids
- TileSettings debug mode now draw the border of the tiles on the GetMap with lines
- Nearest neighbour renderer mode can be set to precise or fast with RenderSettings element in Styles

**Version 2.0.22 2017-03-27**

- Worked on dockerizing and modularizing
- Added extra configuration examples for adaguc workshop 2017

**Version 2.0.20 2016-11-28**

- CCDFDataModel supports NC_STRING types for attributes

**Version 2.0.19 2016-11-20**

- Tiles can now be generated from very big grids in any cartographic projection
- GeoJSON supports line rendering

**Version 2.0.18 2016-11-06**

- Added linear transformation in Nearest neighbour renderer when geographic mappings are equal.

**Version 2.0.17 2016-10-13**

- Support for POI markers

**Version 2.0.18 2016-10-12**

- Support for 365_day calendars

**Version 2.0.13, 2016-08-15:**

- OpenDAP strings are encoded with two dimensions data(numstrings,maxStrlen64) by the NetCDF library. Internally this is now translated to CDF_STRING
- Anydump is able to list strings
- Timeseries/points are now plotted correctly over opendap

**Version 2.0.12, 2016-08-10:**

- Added support for NetCDF4 groups
- Added anydump tool in CCDFDataModel, make with "make anydump"
- Added initial support for TROPOMI
- Added 360_day calendar support for CLIPC
- Bugfix: GetFeatureInfo now works on Byte data
- Bugfix: Layers with groups can now be served over ADAGUC OpenDAP, group separator is replaced by "\_"

**Version 2.0.9, 2016-07-22:**

- AdditionalLayer functionality now works with NetCDF files with two dimensions per variable (only y,x data).
- Added datamask datapostprocessor
- Added include_layer datapostprocessor
- WCS NetCDFDataWriter now supports multiple dataobjects as output.
- WMS GetFeatureInfo can now output multiple data objects when they have the same standard name

**--------**

- Added Dataset configuration option to load additional datasets through the URL
- Added Include configuration option to include additional configuration files

Version 1.4 October 2013

- Inspire view services support

Version 1.3 Augustus 2013

- Added WMS 1.3 support

Version 1.2 (10 June 2013)

- Version made ready for the workshop

Version 1.0.0 (22 August 2011):

New features: \*

Fixed bugs: \*
