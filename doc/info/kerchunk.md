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

-   The filter applies to the name of the object, for example `TG1_20250101.nc.kerchunk.json`. Without a filter the names
    ending in `.json` match.
-   Each reference file is kept in the database under its own URL, for example
    `https://s3.example.com/knmi/tg1/TG1_20250101.nc.kerchunk.json#mode=kerchunk,s3`.
-   A scan of the dataset (`scan.sh -d <dataset>`) adds the reference files that are new, scans the ones that were written
    again (the modification date in the listing changed) and removes the ones that are gone from the bucket. If the
    bucket cannot be listed the scan stops with an error and the database is left as it is.
-   A single reference file is added without listing the bucket with `scan.sh -f '<URL of the reference file>'`. This is
    the way to add files as they arrive when the bucket holds very many of them.
-   A single URL that is not listed has no modification date: it is scanned once. Use `scan.sh -t` to index it again.
-   Listing takes one request per 1000 objects below the prefix. Keeping the reference files under their own prefix,
    apart from the NetCDF files, halves that.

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

Reference files are written with [kerchunk](https://fsspec.github.io/kerchunk/) or with
[VirtualiZarr](https://virtualizarr.readthedocs.io/), one per NetCDF file. Only the header of the NetCDF file is read for
this.

With kerchunk:

```python
import json
import kerchunk.hdf
import kerchunk.netCDF3

url = "s3://knmi/tg1/TG1_20250101.nc"
options = {"endpoint_url": "https://s3.example.com"}

# NetCDF4. For NetCDF3: kerchunk.netCDF3.NetCDF3ToZarr(url, storage_options=options, inline_threshold=20000)
references = kerchunk.hdf.SingleHdf5ToZarr(url, storage_options=options, inline_threshold=20000).translate()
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

-   Put the coordinates and the time in the reference file. Arrays smaller than `inline_threshold` bytes are stored in the
    reference file itself by kerchunk; VirtualiZarr does this for the coordinate variables. A scan then needs one request
    per file, and a map request reads only the chunks of the data.
-   With VirtualiZarr, use `decode_times=False`. Otherwise the time values and their units are written as xarray decodes
    them, not as they are in the file.
-   Write the reference file after the NetCDF file is complete, and write it again when the NetCDF file is replaced: the
    offsets in a reference file are only valid for the file it was made from.
-   kerchunk leaves out NetCDF4 variables that have checksums (fletcher32); VirtualiZarr writes them.
-   kerchunk compresses the small arrays it stores in reference files of NetCDF3 files with blosc. Reading these needs
    adaguc-server built with the blosc library, which the Docker image is.

Performance depends on the chunks of the NetCDF files, as the files are read as they are: a request fetches every chunk
that it touches, whole. A NetCDF3 file has one chunk per variable, or one per time step for variables with an unlimited
dimension. For NetCDF4 files, choose chunks of about the size that a request reads.

What is read
------------

-   Reference files in JSON, version 1 (`{"version": 1, "refs": {...}}`) and version 0, with templates. Not supported:
    generated references (`gen`) and references in Parquet.
-   NetCDF3 files, including variables with an unlimited dimension, and NetCDF4 files with contiguous and chunked
    variables: numeric data types in either byte order, characters and strings, deflate (zlib), shuffle, zstd, blosc and
    checksums (fletcher32, which is not verified). A variable with another filter is listed, and reading it gives an
    error that names the filter.
-   Chunks are fetched with at most `ADAGUC_OBJECTSTORE_MAX_CONNECTIONS` requests at the same time (default 16). Chunks that
    lie next to each other in the file, or less than 64 kB apart, are fetched with one request.
-   Missing data is what the `_FillValue` attribute says. kerchunk moves this attribute of the NetCDF file to the
    `fill_value` of the array; that is read back as `_FillValue`.
-   A chunk that was never written to the NetCDF file holds the `fill_value` of the array. When the array has none, it
    reads as 0, where the NetCDF library gives its default fill value.
-   Per request the reference file is read once and whole. Reference files are not cached between requests; with the
    reference files on disk, a request only reads from S3 what it needs of the NetCDF file.
-   Within a request, chunks that were read are kept in memory, up to 64 MB per process, and not fetched and
    decompressed again. This matters for a cube or time series over levels of a file chunked per vertical column, where
    every level reads all chunks. The chunks are known by their file, offset and length, so two layers on the same
    NetCDF file share them too. The cache is not kept between requests.
-   A reference without offset and length is a whole file. What is read whole is kept in memory and can be at most
    512 MB; this also holds for the reference file itself, and for a file on a web server that does not do range
    requests. Chunks that are read with a range have no limit.

Limits and errors
-----------------

-   A reference file says where its data is read from: any file on the disk of the server, and any URL. So only use
    reference files that you trust, and note who can write to the bucket or directory they are in. A reference file that
    is read over the network cannot refer to files on disk.
-   For the same reason a reference file is not read as automatic resource (`source=`, autowms): only from the
    `FilePath` of a layer.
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
