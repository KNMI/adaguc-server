# Create a WMS service from a Zarr store

- [Back to readme](./Readme.md)
- [Configuration details for FilePath and Zarr stores](../configuration/FilePath.md#zarr-stores)

adaguc-server reads Zarr v2 and v3 stores with its own reader, from disk and over HTTP(S) or S3. A store is configured like a NetCDF file: you point `<FilePath>` at it, name the variable and describe the dimensions. This tutorial does that for a store on disk, then for a store on S3, and ends with a directory of stores that arrive over time.

## Prerequisites

- adaguc-server is running, follow the instructions at [Running adaguc-server with docker](../Running.md).
- The store has the metadata that adaguc-server needs, the same as for a NetCDF file: coordinate variables for the x and y axis (for example `lon` and `lat` with `units` and `standard_name`), a `time` variable with CF `units` (for example `seconds since 1970-01-01 00:00:00`), and the data variable with its `units`. For a Zarr v2 store the dimensions of every array are taken from the `_ARRAY_DIMENSIONS` attribute, which xarray writes. A Zarr v3 store uses the `dimension_names` of the array.
- A store with consolidated metadata, see [Step 4](#step-4-consolidated-metadata-and-what-is-supported).

## Step 1: Get a store

The adaguc-server repository has small test stores in [data/datasets/zarr](../../data/datasets/zarr). They hold the same data as Zarr v2 and v3, with and without consolidated metadata, and with different encodings (compressors, chunk sizes) per array: two time steps, three elevations (0.5, 1 and 1.5 km), and the variables `temperature` (in K) and `reflectivity` (in dBZ) on a 30 x 40 grid between 50°N-55.8°N and 2°E-9.8°E.

Copy one into the adaguc-data folder. A store is a directory, so copy it recursively:

```bash
cp -r ${ADAGUC_PATH}/data/datasets/zarr/v2_consolidated.zarr ${ADAGUC_DATA_DIR}
```

You can also write a store from your own data, for example with xarray. The `.zarr` at the end of the name makes adaguc-server read it as Zarr:

```python
import xarray as xr

ds = xr.open_dataset("my_file.nc")
ds.to_zarr("/data/adaguc-data/my_file.zarr", consolidated=True)
```

## Step 2: Configure a dataset

Create the file `$ADAGUC_DATASET_DIR/zarrtutorial.xml`. Compared to a NetCDF file, only `<FilePath>` is different: it points to the store.

```xml
<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
  <Style name="zarr_temperature">
    <Legend fixedclasses="true">bluewhitered</Legend>
    <Min>265</Min>
    <Max>295</Max>
    <RenderMethod>nearest</RenderMethod>
  </Style>

  <Layer type="database">
    <Name>temperature</Name>
    <Title>Temperature</Title>
    <Variable>temperature</Variable>
    <FilePath filter="">/data/adaguc-data/v2_consolidated.zarr</FilePath>
    <Styles>zarr_temperature</Styles>
    <Dimension name="time" units="ISO8601" interval="PT5M" default="min">time</Dimension>
    <Dimension name="z" units="km" default="min">elevation</Dimension>
  </Layer>
</Configuration>
```

- `<FilePath>` is the path of the store inside the container. The `filter` is for directories of files, and is empty for a single store.
- The `time` dimension has an interval of five minutes, see [Dimension](../configuration/Dimension.md) and [ISO8601 notation](../info/ISO8601.md). The data has two time steps, `2024-05-28T00:00:00Z` and `2024-05-28T00:05:00Z`.
- The `z` dimension is the vertical axis of the store. It is made available in the WMS as the `ELEVATION` dimension: the content of the element is the name of the dimension in the store, the `name` attribute is the name in the service.

The repository has a dataset with all test stores, with a style for `reflectivity` as well: [adaguc.tests.zarr.xml](../../data/config/datasets/adaguc.tests.zarr.xml).

## Step 3: Scan and view

Scan the dataset, so that the dimensions of the store are added to the database:

```bash
docker exec -i -t my-adaguc-server scan.sh -d zarrtutorial
```

The scan prints one `Scan <path of the store>` line for the store: it counts as one file. The WMS is now available at `wms?dataset=zarrtutorial&`. Try a GetMap request:

```
https://yourcomputer/wms?dataset=zarrtutorial&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=temperature&CRS=EPSG:4326&BBOX=49.5,1.5,56.5,10.5&WIDTH=800&HEIGHT=640&FORMAT=image/png&TRANSPARENT=TRUE&STYLES=&TIME=2024-05-28T00:05:00Z&ELEVATION=1.5
```

The result is the same as when the data comes from a NetCDF file: the Zarr reader replaces the NetCDF library for the store, the rest of adaguc-server does not know the difference. A GetFeatureInfo request with `TIME=*&ELEVATION=*&INFO_FORMAT=application/json` returns the values for all times and elevations at a point, for example `{"0.5":{"2024-05-28T00:00:00Z":"287.396362","2024-05-28T00:05:00Z":"287.729492"},"1":{...}}`. The global attribute `adaguc_data_reader = "ADAGUC-ZARR"` of the data tells that the Zarr reader was used. GetFeatureInfo and the other services of adaguc-server work on the layer as well.

Some of the data is missing data: a chunk that is not in the store holds the fill value, which is what the `_FillValue` attribute says (or, in Zarr v2 without `_FillValue` attribute, the `fill_value` of the array). Those pixels have no value and are not drawn: in the test data the south-west part of the map is empty because its chunks only hold the fill value.

## Step 4: Consolidated metadata and what is supported

Opening a store starts with its metadata. The best case is one request, for the consolidated metadata:

- Zarr v2: the `.zmetadata` file. Write it with `consolidated=True` (xarray) or `zarr.consolidate_metadata`.
- Zarr v3: the consolidated metadata in the `zarr.json` of the root group, which zarr-python and xarray write.

Without it the reader reads the `.zgroup`, `.zarray` and `.zattrs` (or `zarr.json`) of every group and array. That needs a listing of the store, which works on disk and on S3, not on plain HTTP. When a store is on S3 and is added by a scan of a directory, only stores with consolidated metadata are indexed, see Step 6.

The reader supports the compressors zlib, gzip, zstd and blosc, and the shuffle filter, for Zarr v2. For Zarr v3 it supports the codecs `bytes`, `transpose`, `vlen-utf8`, `gzip`, `zstd`, `blosc` and `crc32c`. Sharding is not supported yet. The complete list is in [FilePath](../configuration/FilePath.md#zarr-stores). Reading chunks compressed with zstd or blosc needs `libzstd-dev` and `libblosc-dev` when you build adaguc-server yourself; the Docker image has them.

## Step 5: A store on S3 or HTTP(S)

For a store on S3 only the `<FilePath>` changes. Add `#mode=zarr,s3` after the URL, so that adaguc-server reads it as Zarr and signs the requests:

```xml
<Layer type="database">
  <Name>reflectivity</Name>
  <Variable>reflectivity</Variable>
  <FilePath filter="">https://s3.example.com/radar/timesteps/RAD_202405280000.zarr#mode=zarr,s3</FilePath>
  <Styles>zarr_reflectivity</Styles>
  <Dimension name="time" units="ISO8601" interval="PT5M" default="max">time</Dimension>
</Layer>
```

- The URL `s3://bucket/key.zarr` is read from `https://s3.<region>.amazonaws.com/bucket/key.zarr`.
- Give the credentials and the region in the environment of adaguc-server: `AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY`, optionally `AWS_SESSION_TOKEN`, and `AWS_REGION`. The region can also be in the URL: `#mode=zarr,s3&aws.region=eu-west-1`. Without credentials the requests are not signed, which works for public buckets.
- For a store on a plain web server use `#mode=zarr` and without `s3`. Then the store must have consolidated metadata, because a web server cannot be listed.
- Only the chunks of the requested part are fetched, in parallel and decoded on several threads. See `ADAGUC_ZARR_MAX_CONNECTIONS` and `ADAGUC_ZARR_THREADS` in [EnvironmentVariablesAndExitCodes](../EnvironmentVariablesAndExitCodes.md).

## Step 6: A directory of stores

Radar and model data often arrive as one store per time step. Point `<FilePath>` to the directory that holds the stores, and select them with the filter.

On disk this works as it does for files: every directory below it whose name ends in `.zarr` and matches the filter is scanned as one store, also in subdirectories.

```xml
<FilePath filter="^RAD_[0-9]+\.zarr$">/data/adaguc-data/radar/</FilePath>
```

On S3, a URL of which the path ends with a slash is a directory: adaguc-server lists the bucket, and scans every store below it whose name matches the filter.

```xml
<Layer type="database">
  <Name>reflectivity</Name>
  <Variable>reflectivity</Variable>
  <FilePath filter="^RAD_[0-9]+\.zarr$">https://s3.example.com/radar/timesteps/#mode=zarr,s3</FilePath>
  <Styles>zarr_reflectivity</Styles>
  <Dimension name="time" units="ISO8601" interval="PT5M" default="max">time</Dimension>
</Layer>
```

Scan as usual:

```bash
docker exec -i -t my-adaguc-server scan.sh -d zarrtutorial
```

- The scan adds the stores that are new and removes the ones that are gone. If the bucket cannot be listed, the scan stops and the database is left as it is.
- A store is only indexed when it has consolidated metadata. Writers write that last, so a store that is still being written is skipped, and a later scan picks it up.
- A store that was scanned is not scanned again, because a URL has no modification date. Use `scan.sh -t` to index everything again.
- When the bucket holds very many stores, listing it for each scan is slow. You can then add a store when it arrives, without listing. This works for a store on disk too, with its path:

```bash
docker exec -i -t my-adaguc-server scan.sh -d zarrtutorial -f 'https://s3.example.com/radar/timesteps/RAD_202405280000.zarr#mode=zarr,s3'
docker exec -i -t my-adaguc-server scan.sh -d zarrtutorial -f /data/adaguc-data/radar/RAD_202405280000.zarr
```

## Troubleshooting

- **The layer is empty or the scan finds no files.** Check that the path of the store exists in the container, and that for a directory the filter matches the name of the store (`RAD_202405280000.zarr`, not the whole URL).
- **A store on S3 is never indexed in a directory scan.** It has no consolidated metadata. Consolidate it, or configure it as a single store.
- **Reading gives an error that names a codec.** The store uses something that is not supported yet, like sharding. Write the store without it.
- **A variable is missing.** An array with a data type that is not supported (`float16`, complex numbers) is skipped, with a warning in the log.
- **You want the NetCDF library to read the store.** Add `<DataReader>NetCDF</DataReader>` to the layer. That needs a NetCDF library with S3 support and the filter plugins for the compression of the store.
