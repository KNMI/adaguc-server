NetCDF files on S3 with kerchunk references
===========================================

Back to [FilePath](../configuration/FilePath.md)

Step by step: [Serve NetCDF files on S3 with kerchunk references](../tutorials/Serve_NetCDF_files_on_S3_with_kerchunk_references.md)

A [kerchunk](https://fsspec.github.io/kerchunk/) reference file is a small JSON file that describes a NetCDF file: the
variables, their attributes, and for every chunk of data where it is in the NetCDF file (offset and length). With it
adaguc-server reads NetCDF3 and NetCDF4 files that are on S3, on a web server or on disk, without the NetCDF library:

-   Opening a file takes one request, for the reference file. No requests are needed to find the way in the NetCDF file.
-   Only the chunks of the requested part are fetched from the NetCDF file, with HTTP range requests, several at the same
    time.
-   The NetCDF files stay as they are. Nothing is converted or copied.

A reference file describes one NetCDF file. adaguc-server scans reference files like it scans NetCDF files: each one adds
its time steps to the layer.

Configuration
-------------

```xml
<!-- All reference files in a directory on disk, also in its subdirectories. The NetCDF files can be on S3 or on disk -->
<FilePath filter="^.*\.kerchunk\.json$">/data/adaguc-data/tg1/references/</FilePath>

<!-- One reference file on disk -->
<FilePath>/data/adaguc-data/tg1/references/TG1_20250101.nc.kerchunk.json</FilePath>

<!-- All reference files below the prefix tg1/ of the bucket knmi on S3 -->
<FilePath filter="^.*\.kerchunk\.json$">https://s3.example.com/knmi/tg1/#mode=kerchunk,s3</FilePath>

<!-- One reference file on S3, and one on a web server -->
<FilePath>https://s3.example.com/knmi/tg1/TG1_20250101.nc.kerchunk.json#mode=kerchunk,s3</FilePath>
<FilePath>https://www.example.com/tg1/TG1_20250101.nc.kerchunk.json#mode=kerchunk</FilePath>
```

-   A location is read as a reference file when its name ends in `.kerchunk.json`, or when its fragment has `kerchunk` in
    the mode (`#mode=kerchunk`). Reference files with other names, like `.json`, need `<DataReader>KERCHUNK</DataReader>`
    in the layer; without it a `.json` file is read as GeoJSON.
-   `s3` in the mode (`#mode=kerchunk,s3`) tells that the location is on S3: requests are signed when there are
    credentials, and a location ending in a slash is a directory that can be listed.
-   `s3://bucket/key#mode=kerchunk` reads from the endpoint in `AWS_ENDPOINT_URL_S3` or `AWS_ENDPOINT_URL`, or from
    `https://s3.<region>.amazonaws.com` without these.
-   The layer is configured as for NetCDF files: `<Variable>` is the name of the variable in the NetCDF file.

The NetCDF files that a reference file points to are given in the reference file:

| In the reference file | Read from |
| -------- | ------- |
| `https://...`, `http://...` | That URL, with range requests. Not signed, unless it is on the S3 endpoint of the reference file. |
| `s3://bucket/key` | The S3 endpoint of the reference file (with `s3` in the mode), else the endpoint in `AWS_ENDPOINT_URL_S3` or `AWS_ENDPOINT_URL`, else `https://s3.<region>.amazonaws.com`. Signed when there are credentials. |
| `/absolute/path`, `file:///path` | Disk. Only allowed in a reference file that is on disk itself. |
| `relative/path.nc` | Relative to the directory or URL of the reference file. |

Relative paths are an addition of adaguc-server: they let reference files be moved along with the NetCDF files. Other
software (fsspec, xarray) takes them relative to its working directory, so use `s3://` or `https://` URLs in reference
files that others read too.

A directory on S3
-----------------

A URL with `s3` in the mode of which the path ends in a slash is a directory: adaguc-server lists the bucket and scans
every reference file below it whose name matches the filter, like files in a directory on disk.

The bucket is the first part of the path: `https://<endpoint>/<bucket>/<prefix>/`, on AWS for example
`https://s3.eu-west-1.amazonaws.com/my-bucket/tg1/`. A URL with the bucket in the name of the host
(`https://my-bucket.s3.eu-west-1.amazonaws.com/tg1/`) cannot be listed.

-   The filter applies to the name of the object, for example `TG1_20250101.nc.kerchunk.json`. Without a filter the names
    ending in `.json` match.
-   Each reference file is kept in the database under its own URL, for example
    `https://s3.example.com/knmi/tg1/TG1_20250101.nc.kerchunk.json#mode=kerchunk,s3`.
-   A scan of the dataset (`scan.sh -d <dataset>`) adds the reference files that are new, scans the ones that were written
    again (the modification date in the listing changed) and removes the ones that are gone from the bucket. If the
    bucket cannot be listed the scan stops with an error and the database is left as it is.
-   A single reference file is added without listing the bucket with `scan.sh -f '<URL of the reference file>'`. This is
    the way to add files as they arrive when the bucket holds very many of them. See
    [Adding a single file](#adding-a-single-file) for what the URL has to be.
-   A single URL that is not listed has no modification date: it is scanned once. Use `scan.sh -t` to index it again.
-   Listing takes one request per 1000 objects below the prefix. Keeping the reference files under their own prefix,
    apart from the NetCDF files, halves that.

### Adding a single file

`scan.sh -f '<URL>'` adds one reference file to the layers that have its directory as `FilePath`. The URL has to be the
one that a listing of the directory gives for the file, because that is how the file is known in the database:

-   It starts with the URL of the directory, as it is in the `FilePath`, followed by the rest of the key of the object.
-   The key is percent encoded: letters, digits and `-`, `_`, `.`, `~` and `/` stay as they are, every other byte is
    written as `%` and two hexadecimal digits. A space is `%20`. In Python:
    `urllib.parse.quote(key, safe="/-_.~")`.
-   It ends with the fragment of the `FilePath`, the same one: `#mode=kerchunk,s3`.
-   The name of the object matches the filter of the `FilePath`.

For the directory `https://s3.example.com/knmi/tg1/#mode=kerchunk,s3` and the object
`tg1/2025/TG1 20250101.nc.kerchunk.json` in the bucket `knmi` that is
`https://s3.example.com/knmi/tg1/2025/TG1%2020250101.nc.kerchunk.json#mode=kerchunk,s3`.

-   With `-d <dataset>` the file is scanned for that dataset. Without it adaguc-server looks in all dataset
    configurations for layers that have the file in their directory. When none has, for example because the fragment
    differs, nothing is scanned and `scan.sh` ends with exit code 64 (no matching datasets).
-   `-x` (`scan.sh -xf`) removes a file on disk that no dataset has. For a URL nothing is removed, although `scan.sh`
    says that the file is deleted and ends with exit code 68.

### Retention

adaguc-server cannot remove objects from S3. With a `retentionperiod` on the `FilePath` and the cleanup system on (see
[FilePath](../configuration/FilePath.md)), a reference file that is older than the period is removed from the database
only. For each one the log has `Unable to remove file from FS`; the scan itself succeeds.

The object is still in the bucket. So the next scan that lists the bucket (`scan.sh -d <dataset>`) finds it as a new
file: it is read and added again, and removed again by the cleanup. That takes a request per old object on every such
scan. To prevent this, let the bucket remove old objects itself, with a lifecycle rule of about the retention period,
for the reference files and for the NetCDF files. Files that are added with `scan.sh -f` are not found again.

Without a `retentionperiod`, a scan of the dataset removes the files from the database that are gone from the bucket.
Until that scan, a request for such a file gives an error.

### Credentials and region

Credentials are taken from the first of these that is there:

-   `env`: the environment variables `AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY` and `AWS_SESSION_TOKEN` (optional).
-   `container-role`, specific to AWS: the container credentials endpoint, as AWS gives it to containers with a role.
    On ECS (also Fargate) this is the task role, through `AWS_CONTAINER_CREDENTIALS_RELATIVE_URI`; on EKS with Pod
    Identity through `AWS_CONTAINER_CREDENTIALS_FULL_URI` and `AWS_CONTAINER_AUTHORIZATION_TOKEN_FILE`. AWS sets these
    variables, so a task role with `s3:GetObject` (and `s3:ListBucket` for a directory) is all that is needed. These
    credentials are temporary: each process keeps them, and fetches new ones from 15 minutes before they expire. When
    the endpoint cannot be reached, the error is logged and the credentials it gave before are used until 10 minutes
    before they expire; after that the requests are not signed.

The order and the refresh times are those of botocore, the library that boto3 uses. The log says once per process
which of the two gave the credentials: `Found S3 credentials via [env]` or `Found S3 credentials via [container-role]`.

The region is taken from `AWS_REGION` (or `AWS_DEFAULT_REGION`, default `us-east-1`); `aws.region=` in the fragment
overrides it, like `#mode=kerchunk,s3&aws.region=eu-west-1`. Without credentials the requests are not signed, which
works for public buckets. Only requests to the S3 endpoint are signed: credentials are not sent to other hosts that a
reference file names.

Writing reference files
-----------------------

Reference files are written one per NetCDF file: with `anydump`, the command line tool of adaguc-server, or with
[kerchunk](https://fsspec.github.io/kerchunk/) or [VirtualiZarr](https://virtualizarr.readthedocs.io/) in Python. Only
the header of the NetCDF file is read for this, and the small variables that go into the reference file.

### With anydump

`anydump -kerchunk` writes the reference file of a NetCDF3 or NetCDF4 file that is on disk, on a web server or on S3.
`anydump` is built with adaguc-server (`bin/anydump`) and is in the Docker image
(`/adaguc/adaguc-server-master/bin/anydump`); it needs no Python.

```bash
# For a NetCDF file that adaguc-server reads from disk
anydump -kerchunk -o /data/adaguc-data/tg1/TG1_20250101.nc.kerchunk.json /data/adaguc-data/tg1/TG1_20250101.nc

# For a NetCDF file on S3
anydump -kerchunk -o TG1_20250101.nc.kerchunk.json s3://knmi/tg1/TG1_20250101.nc

# For a NetCDF file on a web server or in a public bucket
anydump -kerchunk -o TG1_20250101.nc.kerchunk.json https://data.example.org/tg1/TG1_20250101.nc

# From a copy on disk of a NetCDF file that adaguc-server reads from S3
anydump -kerchunk -location s3://knmi/tg1/TG1_20250101.nc -o TG1_20250101.nc.kerchunk.json TG1_20250101.nc
```

The NetCDF file is the last argument:

| NetCDF file | Where it is read from |
| -------- | ------- |
| A path | Disk |
| `https://<host>/<path>` or `http://...` | A web server or a public bucket, without credentials |
| `s3://<bucket>/<key>` | S3, at the endpoint in `AWS_ENDPOINT_URL_S3` or `AWS_ENDPOINT_URL`, and without those at AWS |
| `https://<host>/<bucket>/<key>#mode=s3` | S3, at the endpoint in the URL |

The requests to S3 are signed with the credentials and for the region that adaguc-server reads with, see
[Credentials and region](#credentials-and-region). So in a container with a task role nothing has to be set, and
`#mode=s3&aws.region=eu-west-1` gives the region in the URL.

| Option | What it does |
| -------- | ------- |
| `-kerchunk` | Write kerchunk references |
| `-location <location>` | Where the NetCDF file is read from when the references are used: a URL like `s3://knmi/tg1/TG1_20250101.nc` or `https://...`, or a path. A relative path is relative to the reference file, see [Configuration](#configuration). Default: where the NetCDF file is now, so its absolute path or its URL |
| `-inline <bytes>` | Variables that take less than this many bytes in the NetCDF file are stored in the reference file. Default 20000; 0 stores none |
| `-o <reference file>` | The file to write, on disk. It appears when it is complete, so a scan never reads half a file. Default: the standard output |

It ends with exit code 0, or with 1 and the reason on the standard error; then no file is written.

How the reference file is made:

-   A NetCDF4 file is read with the HDF5 library: the groups, dimensions, variables and attributes as the NetCDF
    library shows them, where the chunks are, and with which filters they were written. Of a NetCDF3 file all of this
    is in its header. The data is not read, so this takes a fraction of a second, also for a large file.
-   A variable is stored in the reference file when all its chunks together are small, with the bytes that it has in
    the NetCDF file. So the coordinates and the time are stored, and the small chunks of a large variable are not.
    Nothing is compressed again: reading these does not need blosc.
-   What cannot be pointed to is always stored in the reference file: strings of any length, and data that HDF5 keeps
    in the header of a dataset (compact storage).
-   NetCDF4 variables with checksums (fletcher32) are written, with the filters in the order of the file.
-   Chunks that were never written to a NetCDF4 file are not in the reference file. They read as the `_FillValue`, and
    for a variable without one as the default fill value of the NetCDF library, like the NetCDF library reads them.
-   A HDF5 file that was not written by the NetCDF library gets the dimensions that the NetCDF library makes for it:
    `phony_dim_0`, `phony_dim_1` and so on, one for every length in a group.
-   The file is written like kerchunk writes it, so other readers of kerchunk references can use it. Every reference
    is on its own line.

How a file that is not on disk is read:

-   With range requests, for the headers and for the small variables that go into the reference file. The NetCDF file
    is not downloaded, and the server has to do range requests, which S3 does.
-   The file is read in blocks of 32 kB, which are kept. The first request reads 128 kB, which usually has the header
    of a NetCDF3 file, and of a NetCDF4 file everything but the index of the chunks. A read that goes on where the
    previous one ended reads twice as much as that one, up to 1 MB.
-   A NetCDF4 variable with many chunks has an index of its chunks that is spread over the file, in pieces of a few
    kB. When a piece of it lists others, those are read at the same time, with up to
    `ADAGUC_OBJECTSTORE_MAX_CONNECTIONS` requests (default 16).
-   For example, a NetCDF4 file of 227 MB with 5252 chunks takes 113 requests that read 4.9 MB together. With 30 ms
    per request, on a test server, that took 0.75 seconds; with the pieces of the index read one after the other it
    took 8.7 seconds.

What it does not do:

-   It refuses a file with a variable that it cannot describe, and names the variable: one of a user-defined type
    (compound, enum, opaque, variable length), one with texts of a fixed length of more than one character, one with a
    filter other than deflate, shuffle, fletcher32, zstd and blosc (like szip), and one with its data in another file.
-   It writes the reference file to disk, not to S3. Copy the reference files to the bucket yourself, after the NetCDF
    files are there, and add them with a scan: see [A directory on S3](#a-directory-on-s3).

To check a reference file:

-   `anydump -h <reference file>` shows its dimensions, variables and attributes as adaguc-server reads them, and
    `anydump -v <variable> <reference file>` the values of a variable, which reads from where the references point to.
    The name of the file has to end in `.kerchunk.json`.
-   `bin/CCDFDataModel/testkerchunk <NetCDF file> <reference file>`, in a build of adaguc-server, reads every variable
    through the references and with the NetCDF library, and tells what differs. The NetCDF file has to be on disk for
    this.

### With kerchunk or VirtualiZarr

With kerchunk:

```python
import json
import kerchunk.hdf
import kerchunk.netCDF3

import kerchunk.utils

url = "s3://knmi/tg1/TG1_20250101.nc"
options = {"endpoint_url": "https://s3.example.com"}

# NetCDF4
references = kerchunk.hdf.SingleHdf5ToZarr(url, storage_options=options, inline_threshold=0, error="raise").translate()
# Variables of less than 20000 bytes, like the coordinates and the time, go into the reference file
references = kerchunk.utils.inline_array(references, threshold=20000, remote_options=options)
references = kerchunk.utils.consolidate(references)

# NetCDF3, instead of the three lines above
# references = kerchunk.netCDF3.NetCDF3ToZarr(url, storage_options=options, inline_threshold=20000).translate()

with open("TG1_20250101.nc.kerchunk.json", "w") as file:
    json.dump(references, file)
```

With VirtualiZarr:

```python
from obstore.store import S3Store
from virtualizarr import open_virtual_dataset
from virtualizarr.parsers import HDFParser  # NetCDF3Parser for NetCDF3
from virtualizarr.registry import ObjectStoreRegistry

registry = ObjectStoreRegistry({"s3://knmi": S3Store("knmi", endpoint="https://s3.example.com")})
dataset = open_virtual_dataset("s3://knmi/tg1/TG1_20250101.nc", registry=registry, parser=HDFParser(), decode_times=False)
dataset.vz.to_kerchunk("TG1_20250101.nc.kerchunk.json", format="json")
```

-   Put the coordinates and the time in the reference file. A scan then needs one request per file, and a map request
    reads only the chunks of the data. With kerchunk, `inline_array` stores the variables that are smaller than its
    `threshold` in the reference file, as does the `inline_threshold` of `NetCDF3ToZarr`; VirtualiZarr does this for
    the coordinate variables.
-   Leave the `inline_threshold` of `SingleHdf5ToZarr` at 0 for NetCDF4 files. It is compared with each chunk, not with
    the variable. A large variable with small chunks, like compressed chunks of 75 x 75 values, would be copied into the
    reference file chunk by chunk, and the reference file gets larger than the NetCDF file.
-   Use `error="raise"`. Without it kerchunk leaves out a variable that it cannot translate, like one compressed with
    szip or lzf, with only a warning. A layer of that variable then has nothing to read.
-   With VirtualiZarr, use `decode_times=False`. Otherwise the time values and their units are written as xarray decodes
    them, not as they are in the file.
-   Write the reference file after the NetCDF file is complete, and write it again when the NetCDF file is replaced: the
    offsets in a reference file are only valid for the file it was made from.
-   kerchunk (0.2.10) cannot translate NetCDF4 variables that have checksums (fletcher32): it leaves them out, or fails
    with `error="raise"`. VirtualiZarr writes them. adaguc-server reads such a variable when its reference file has:
    -   `fletcher32` in the `filters` of the `.zarray`, at its place in the order in which the filters were applied.
        The NetCDF library applies the checksum first:
        `[{"id": "fletcher32"}, {"id": "shuffle", ...}, {"id": "zlib", ...}]`;
    -   the whole chunk as its length, with the 4 bytes of the checksum.

    `anydump -kerchunk` writes them like this. To write these with kerchunk, its translator has to be extended to do
    the same. The checksum is not verified.
-   The references can be made from a copy of the NetCDF file on disk, for the place where the file is on S3:
    `SingleHdf5ToZarr(open(path, "rb"), url="s3://knmi/tg1/TG1_20250101.nc", ...)` writes that URL in the references.
    `NetCDF3ToZarr` writes the path that it read: replace it in the references, the first of `[path, offset, length]`.
    `inline_array` reads the variables that it stores from where the references point to.
-   kerchunk compresses the arrays it stores in the reference file with blosc: those of `inline_array`, and those of
    NetCDF3 files. Reading these needs adaguc-server built with the blosc library, which the Docker image is.

Performance depends on the chunks of the NetCDF files, as the files are read as they are: a request fetches every chunk
that it touches, whole. A NetCDF3 file has one chunk per variable, or one per time step for variables with an unlimited
dimension. For NetCDF4 files, choose chunks of about the size that a request reads.

A reference file next to its NetCDF file
----------------------------------------

A reference file tells the same as the header of the NetCDF file, and adds where every chunk of data is. It does so in
the words of [Zarr](https://zarr-specs.readthedocs.io/en/latest/v2/v2.0.html) (version 2): a variable is an array, with
a `.zarray` entry for how it is stored and a `.zattrs` entry for its attributes.

The example is test data of this repository:

-   the NetCDF file `data/datasets/kerchunk/netcdf/kerchunktest_netcdf4.nc`;
-   its reference file `data/datasets/kerchunk/references_kerchunk/kerchunktest_netcdf4.nc.kerchunk.json`, written with
    kerchunk.

`ncdump -hs` shows the header of the NetCDF file. With `-s` it also shows how the data is stored, in the attributes
that start with an underscore. These are the parts for the variables `lat` and `temperature`:

```
$ ncdump -hs data/datasets/kerchunk/netcdf/kerchunktest_netcdf4.nc
netcdf kerchunktest_netcdf4 {
dimensions:
	time = UNLIMITED ; // (3 currently)
	lat = 19 ;
	lon = 25 ;
	station = 3 ;
variables:
	double lat(lat) ;
		lat:units = "degrees_north" ;
		lat:standard_name = "latitude" ;
		lat:_Storage = "contiguous" ;
		lat:_Endianness = "little" ;
	float temperature(time, lat, lon) ;
		temperature:_FillValue = -9999.f ;
		temperature:units = "K" ;
		temperature:standard_name = "air_temperature" ;
		temperature:long_name = "Temperature" ;
		temperature:grid_mapping = "crs" ;
		temperature:valid_range = 200.f, 330.f ;
		temperature:_Storage = "chunked" ;
		temperature:_ChunkSizes = 1, 10, 13 ;
		temperature:_Shuffle = "true" ;
		temperature:_DeflateLevel = 4 ;
		temperature:_Endianness = "little" ;

// global attributes:
		:title = "Test data for the kerchunk reader of adaguc-server, NetCDF4" ;
		:Conventions = "CF-1.8" ;
}
```

The reference file has these entries for the same. The entries of the other variables are left out:

```json
{
  "version": 1,
  "refs": {
    ".zgroup": {"zarr_format": 2},
    ".zattrs": {"title": "Test data for the kerchunk reader of adaguc-server, NetCDF4", "Conventions": "CF-1.8"},

    "lat/.zarray": {
      "shape": [19], "chunks": [19], "dtype": "<f8", "fill_value": null, "order": "C",
      "filters": null, "compressor": null, "dimension_separator": ".", "zarr_format": 2
    },
    "lat/.zattrs": {"_ARRAY_DIMENSIONS": ["lat"], "units": "degrees_north", "standard_name": "latitude"},
    "lat/0": ["../netcdf/kerchunktest_netcdf4.nc", 2089, 152],

    "temperature/.zarray": {
      "shape": [3, 19, 25], "chunks": [1, 10, 13], "dtype": "<f4", "fill_value": -9999.0, "order": "C",
      "filters": [{"id": "shuffle", "elementsize": 4}, {"id": "zlib", "level": 4}], "compressor": null,
      "dimension_separator": ".", "zarr_format": 2
    },
    "temperature/.zattrs": {
      "_ARRAY_DIMENSIONS": ["time", "lat", "lon"], "units": "K", "standard_name": "air_temperature",
      "long_name": "Temperature", "grid_mapping": "crs", "valid_range": [200.0, 330.0]
    },
    "temperature/0.0.0": ["../netcdf/kerchunktest_netcdf4.nc", 28289, 323],
    "temperature/0.0.1": ["../netcdf/kerchunktest_netcdf4.nc", 27962, 327],
    "temperature/0.1.0": ["../netcdf/kerchunktest_netcdf4.nc", 29261, 305],
    "temperature/0.1.1": ["../netcdf/kerchunktest_netcdf4.nc", 29566, 296],
    "temperature/2.0.0": ["../netcdf/kerchunktest_netcdf4.nc", 28954, 307],
    "temperature/2.0.1": ["../netcdf/kerchunktest_netcdf4.nc", 28612, 342],
    "temperature/2.1.0": ["../netcdf/kerchunktest_netcdf4.nc", 36282, 301],
    "temperature/2.1.1": ["../netcdf/kerchunktest_netcdf4.nc", 36583, 300]
  }
}
```

In the file itself the values of `.zgroup`, `.zarray` and `.zattrs` are strings that hold JSON, like
`"lat/.zattrs": "{\"_ARRAY_DIMENSIONS\":[\"lat\"], ...}"`. Above they are written out to make them readable.

What the header of the NetCDF file says is found back like this:

| In the NetCDF file (`ncdump -hs`) | In the reference file |
| -------- | ------- |
| The variable `temperature` | The entries of which the key starts with `temperature/` |
| Its dimensions: `temperature(time, lat, lon)` | `_ARRAY_DIMENSIONS` in `temperature/.zattrs`. kerchunk adds this attribute; adaguc-server uses it for the dimensions and does not show it as an attribute |
| The sizes of the dimensions: `time = 3`, `lat = 19`, `lon = 25` | `shape` of each array that has the dimension. Dimensions have no entry of their own, and that `time` is unlimited is not kept |
| The type `float` and `_Endianness = "little"` | `dtype`: `<f4` is little endian (`<`), floating point (`f`), 4 bytes |
| `_ChunkSizes = 1, 10, 13` | `chunks` |
| `_Storage = "contiguous"`, of `lat` | One chunk that holds the whole variable: `chunks` is the same as `shape`, and the only key is `lat/0` |
| `_Shuffle = "true"` and `_DeflateLevel = 4` | `filters`: shuffle and zlib, in the order in which they were applied. Reading undoes the last one first |
| `_FillValue = -9999.f` | `fill_value` in `.zarray`. It is no longer in `.zattrs`; adaguc-server gives it back as `_FillValue` |
| The other attributes of the variable | `temperature/.zattrs` |
| The global attributes | `.zattrs` |
| The data | Per chunk an entry `temperature/<time>.<lat>.<lon>` |

The key of a chunk has the number of the chunk along each dimension, counted from 0. The grid of 19 x 25 is cut in
chunks of 10 x 13, so there are 2 x 2 chunks per time step. `temperature/0.1.0` is the chunk of the first time step
with rows 10 to 18 and columns 0 to 12. The chunks at the end are only partly used: there is no row 19.

The value of a chunk is where it is: the NetCDF file, the offset of its first byte and its number of bytes. Here the
file is given relative to the reference file; it can also be a URL like `s3://bucket/key`, see
[Configuration](#configuration). The bytes are the chunk as it is stored, so compressed.

Other things that this reference file shows:

-   A variable of 3 time steps with 2 x 2 chunks has 12 chunks, but 8 are listed. The chunks of the second time step
    (`temperature/1.0.0` and so on) were never written to the NetCDF file. They read as the `fill_value`.
-   Small data is in the reference file itself, not as a place in the NetCDF file: `"level/0": "base64:////+wAAA+M..."`.
    This file was written with `inline_threshold=100`, so that holds for chunks under 100 bytes. Reading these takes
    no request.
-   The NetCDF file has a variable `checked` that is not in the reference file: it has checksums (fletcher32), and
    kerchunk leaves such variables out. A variable that is not in the reference file does not exist for adaguc-server.
-   `ncdump` also shows `_NCProperties`, `_Format` and more of these as global attributes. They describe the file, they
    are not attributes in it, and they are not in the reference file.

The directory `data/datasets/kerchunk/references_virtualizarr` has the reference file that VirtualiZarr writes for the
same NetCDF file, and both directories have one for a NetCDF3 file. `data/datasets/kerchunk/create_kerchunk_test_data.py`
writes them all.

### Reading a chunk by hand

A reference is all that is needed to read a chunk, without the NetCDF library. This reads `temperature/0.0.1` with
what its `.zarray` says, from the root of the repository:

```python
import zlib
import numpy as np

with open("data/datasets/kerchunk/netcdf/kerchunktest_netcdf4.nc", "rb") as file:
    file.seek(27962)         # The offset
    stored = file.read(327)  # The length

data = zlib.decompress(stored)                               # Undo the last filter: zlib
data = np.frombuffer(data, "u1").reshape(4, -1).T.tobytes()  # Undo the first filter: shuffle, elementsize 4
chunk = np.frombuffer(data, "<f4").reshape(1, 10, 13)        # dtype and chunks

print(chunk[0, 0])
# [  281.23383   280.49396   279.83676   279.27383   278.81525   278.46912
#    278.24158   278.1367    278.15628   278.30002   278.56534   278.94757
#  -9999.     ]
```

These are the values of the first time step and the first row, from column 13 on, as `ncdump -v temperature` shows
them. The last value is the fill value: the chunk has 13 columns, and only 12 of them are in the grid. adaguc-server
does the same, with a range request for the bytes when the file is on S3: see the next section.

How a request is read
---------------------

The NetCDF library is not used. adaguc-server finds every chunk through the reference file, fetches the chunks itself
and decodes them. A read of a variable goes through these steps:

```mermaid
flowchart TD
    opening["<b>1 - Open</b><br/>Read the reference file, with one request:<br/>the variables, their attributes, and where every chunk is"]
    selecting["<b>2 - Select</b><br/>adaguc-server asks a part of a variable (start, count, stride).<br/>The reader works out which chunks hold that part"]
    where{"Where is<br/>the chunk?"}
    cached["In the chunk cache,<br/>already decoded"]
    inline["In the reference<br/>file itself"]
    missing["Nowhere:<br/>the fill value"]
    fetching["<b>3 - Fetch</b><br/>In the NetCDF file: range requests,<br/>nearby chunks together, several at the same time"]
    decoding["<b>4 - Decode</b><br/>Decompress, undo the filters,<br/>check the size, fix the byte order"]
    copying["<b>5 - Copy</b><br/>The selected values of the chunk go to the output"]
    opening --> selecting --> where
    where --> cached --> copying
    where --> missing --> copying
    where --> inline --> decoding
    where --> fetching --> decoding
    decoding --> copying
    decoding -. "fetched chunks are kept" .-> cached
```

### 1. Opening

-   The reference file is read whole, with one request, and once per request to adaguc-server. From its `.zarray` and
    `.zattrs` entries adaguc-server makes the variables, dimensions and attributes, as the NetCDF reader makes them from
    the header of a NetCDF file. Nothing is read from the NetCDF file yet.
-   Coordinate variables that are in the reference file itself (see [Writing reference files](#writing-reference-files))
    cost no request. Coordinate variables that are not, and that are one chunk of at most 1 MB, are fetched together
    when the first of them is asked: one round of requests, not one per variable.
-   Reference files are not kept between requests. With the reference files on disk, a request only reads from S3 what it
    needs of the NetCDF file.

### 2. Which chunks

adaguc-server asks a part of a variable: per dimension a start, a count and a stride. A map asks one time step and one
level of the whole grid, or only the part of the grid that is in view. GetFeatureInfo asks one grid cell.

-   Per dimension the reader works out which chunks hold selected indices. The chunks to read are all combinations of
    these.
-   Each chunk has a key, like `air-temperature-ml/3.0.7.12`. The reference file gives for that key the NetCDF file, the
    offset and the length.
-   A chunk is always read whole, also when one value of it is needed.
-   A chunk that is in the reference file itself needs no request. A chunk that is in neither holds the fill value.

### 3. Fetching, in parallel

All chunks that one read needs are collected first. The ones that are not in the chunk cache are fetched together:

-   The chunks are sorted on file and offset. Chunks of the same file that lie next to each other, or less than 64 kB
    apart, are fetched with one range request, of at most 16 MB. adaguc-server starts a process per request, so a
    connection costs more than some bytes that are not needed.
-   The requests run at the same time, at most `ADAGUC_OBJECTSTORE_MAX_CONNECTIONS` of them (default 16). This is done
    with libcurl in one thread. Connections are kept open in the process: the chunks are fetched over the connection
    that the reference file came over.
-   Requests to S3 are signed (AWS Signature Version 4) when there are credentials.
-   A request that fails on the connection, or that gets HTTP status 429 or 5xx, is tried up to 3 times. A connection
    may take 10 seconds, a request 120 seconds.
-   A web server that does not do range requests sends the whole file. That works, for files up to 512 MB.
-   NetCDF files on disk are read one chunk after another.

Not in parallel are the things that adaguc-server reads one after another: the files of a time series over several
files, the levels of a cube, and the layers of a map. Each of these is a read of its own, which fetches its chunks in
parallel.

### 4. Decoding

Each response is handled when it arrives, while the other requests continue. It is cut into its chunks, and each chunk
is decoded as the `.zarray` of the variable says:

1.  Decompress with the `compressor`: zlib (the deflate of NetCDF4), zstd or blosc.
2.  Undo the `filters`, the last one first: shuffle is undone, and the checksum of fletcher32 is removed. The checksum
    is not verified.
3.  Check that the chunk now has the size of a chunk of the variable. A chunk that decompresses to more is refused, so
    that a damaged file cannot take all memory.
4.  Swap the bytes of the values when the file has another byte order than the machine.

Decoding runs in one thread: chunks are decoded one at a time, during the downloads of the others. A NetCDF3 file and a
contiguous NetCDF4 variable have no compression: their chunks only get step 3 and 4.

### 5. Copying

The selected values of the decoded chunk are copied to their place in the output, in rows where the stride allows.
After that the data is as the NetCDF reader gives it: adaguc-server converts the data type, and applies `scale_factor`
and `add_offset`, in the same way for both.

### The chunk cache

Decoded chunks are kept in memory, up to 64 MB per process, and not fetched and decoded again. The environment variable
`ADAGUC_CHUNK_CACHE_MB` sets another size, in megabytes.

-   A chunk is known by its NetCDF file, offset and length, and by how it is decoded. So two layers on the same NetCDF
    file share chunks, also through different reference files.
-   This matters when a request reads the same chunks more than once. With chunks that hold all levels, every level of
    a cube or of a GetFeatureInfo over the levels reads the same chunks.
-   When the cache is full, the chunks that were used longest ago make place. All chunks of a read are looked up before
    new ones are added. So when a field is larger than the cache, reading it again only fetches the part that did not
    fit.
-   The cache lives as long as the process: one request. It is not kept between requests.
-   Chunks that are in the reference file itself are not kept in the cache: they are in memory already.
-   `ADAGUC_CHUNK_CACHE_MB` is also the size of the chunk cache of the NetCDF library, for NetCDF files that are read
    without reference files. So one setting holds for a file however it is read. The two differ in what the size is
    for: the NetCDF library keeps that much per variable of each file, this cache keeps it for all files together.
-   Choose a size that holds the chunks that one read touches. A larger cache only uses memory for chunks that were
    read.

### An example

A model file with a variable of 12 time steps, 90 levels and a grid of 564 x 676, as 16 bit integers. It is compressed
with deflate and shuffle, in chunks of 1 x 90 x 30 x 30: a chunk holds all levels of a part of the grid of 30 x 30.
One chunk is 162 kB when decoded. The field of one time step is 437 chunks: 19 MB in the file, 71 MB decoded.

| Request | Chunks read | Fetched | Time |
| -------- | ------- | ------- | ------- |
| GetFeatureInfo, 90 levels in one point | 1, used 90 times | under 1 MB | 0.2 s |
| GetMap, one level, whole grid | 437 | 20 MB | 0.5 s |
| WCS GetCoverage, 5 levels, whole grid | 437, used 5 times | 25 MB | 0.7 s |
| WCS GetCoverage, 20 levels, whole grid | 437, used 20 times | 42 MB | 1.8 s |

Fetched is everything the request read over the network, the reference file included. The times are with the S3 server
on the same machine. Over a network the fetching takes longer; the number of requests and bytes stays the same.

-   The GetFeatureInfo reads the same chunk for each of the 90 levels. It is fetched and decoded once.
-   The chunks of a time step lie next to each other in this file, so the 437 chunks of the map take only 3 requests:
    one of 16 MB, one of 1.5 MB and one of 1.7 MB.
-   The map shows one level, but fetches all 90: the chunks hold all levels. With chunks of a few levels a map would
    fetch much less. This is the choice to make when the NetCDF files are written.
-   The field is 71 MB decoded and the cache held 64 MB, its default. So each extra level of the coverage fetches about
    1 MB again: the part that did not fit, not the whole field. With `ADAGUC_CHUNK_CACHE_MB=128` the field fits.

### In the code

| Part | Code |
| -------- | ------- |
| The reader: opening, which chunks, copying | `CCDFDataModel/CCDFKerchunkIO.cpp` |
| Reading and parsing the reference file | `CCDFDataModel/kerchunk/KerchunkReferences.cpp` |
| Decompression and filters | `CCDFDataModel/kerchunk/KerchunkCodecs.cpp` |
| The chunk cache | `CCDFDataModel/kerchunk/KerchunkChunkCache.cpp` |
| Range requests, in parallel | `CCDFDataModel/objectstore/ByteRangeReader.cpp` |
| S3 credentials and signing | `CCDFDataModel/objectstore/S3Credentials.cpp`, `ObjectStoreUtils.cpp` |
| Listing a bucket for the scan | `adagucserverEC/utils/S3ObjectLister.cpp` |
| Writing reference files (`anydump -kerchunk`) | `CCDFDataModel/kerchunk/KerchunkWriter.cpp`, `adagucserverEC/anydump.cpp` |
| Reading a NetCDF file in blocks, also with the HDF5 library | `CCDFDataModel/objectstore/BufferedFile.cpp`, `Hdf5BufferedFileDriver.cpp` |
| Tests | `CCDFDataModel/testkerchunk.cpp`, `tests/AdagucTests/TestKerchunk.py`, `tests/AdagucTests/TestKerchunkAnydump.py` |

What is read
------------

-   Reference files in JSON, version 1 (`{"version": 1, "refs": {...}}`) and version 0, with templates. Not supported:
    generated references (`gen`) and references in Parquet.
-   NetCDF3 files, including variables with an unlimited dimension, and NetCDF4 files with contiguous and chunked
    variables: numeric data types in either byte order, characters and strings, deflate (zlib), shuffle, zstd, blosc and
    checksums (fletcher32, which is not verified). A variable with another filter is listed, and reading it gives an
    error that names the filter.
-   Missing data is what the `_FillValue` attribute says. kerchunk moves this attribute of the NetCDF file to the
    `fill_value` of the array; that is read back as `_FillValue`.
-   A chunk that was never written to the NetCDF file holds the `fill_value` of the array. When the array has none, it
    reads as 0, where the NetCDF library gives its default fill value. `anydump -kerchunk` writes that default as the
    `fill_value` of a variable that has such chunks.
-   A reference without offset and length is a whole file. What is read whole is kept in memory and can be at most
    512 MB; this also holds for the reference file itself, and for a file on a web server that does not do range
    requests. Chunks that are read with a range have no limit.

Limits and errors
-----------------

-   A reference file says where its data is read from: any file on the disk of the server, and any URL. So only use
    reference files that you trust, and note who can write to the bucket or directory they are in. A reference file that
    is read over the network cannot refer to files on disk.
-   For the same reason a reference file that is read as automatic resource (`source=`, autowms) can only point to
    files on disk that are in the directories of automatic resources (the `Dir` elements of `AutoResource`), also after
    following symbolic links. A reference file that points to any other file, or to a URL, is refused as a whole; put
    such a reference file in the `FilePath` of a layer. In autowms the name of the reference file has to end in
    `.kerchunk.json`.
-   When reading fails, the error that the client gets says what went wrong, like
    `Unable to read from the object store: it does not exist (HTTP status 404)`. The URL and what the server answered
    are in the log of adaguc-server, in the line before it.
-   Requests go through the proxy in `HTTPS_PROXY` or `HTTP_PROXY`, and an endpoint with certificates of its own CA is
    reached with `SSL_CERT_FILE` or `CURL_CA_BUNDLE`, as libcurl reads these.

Building
--------

Reading over HTTP(S) and from S3 needs libcurl 7.75 or newer. The zstd and blosc libraries are optional: without them
adaguc-server builds, and reading a variable that is compressed with zstd or blosc gives an error that says so. The
Docker image has both.
