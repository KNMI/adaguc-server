AutoResource (enableautoopendap, enablelocalfile)
==============================================================

Back to [Configuration](./Configuration.md)

AutoResource enables the creation of WMS services on the fly from
local files. This can be useful to create WMS services on the fly on a
bunch of files residing in a directory.

-   enableautoopendap - No longer supported and always ignored: letting
    the server fetch an arbitrary external OPeNDAP/HTTP(S) URL given by
    a client was a server-side request forgery (SSRF) risk and has been
    removed.
-   enablelocalfile - Set to true to allow the server to read the files
    in the directories of the [Dir](Dir.md) elements, which must be
    configured. A Dir is a directory on disk, or a directory of Zarr
    stores on S3.

  
```xml
    <AutoResource enableautoopendap="false" enablelocalfile="true" >
      <Dir basedir="/data/sdpkdc/" prefix="/data/sdpkdc/"/>
      <Dir basedir="/data/omi/" prefix="/data/omi/"/>
    </AutoResource>
```

Files can now be accessed by adding source=myfile.nc to the
WMS and WCS urls, with the path of the file below a Dir.

-   See [Dir](Dir.md) for configuration of the Dir element
-   When using AutoResource, a style with name "auto" needs to be
    configured, see [Style](Style.md)

Listing what can be served (AutoWMS)
------------------------------------

The server lists the datasets and the files it can serve, to browse them like a file system:

`SERVICE=AUTOWMS&REQUEST=GETFILES&PATH=<path>`

-   `PATH=` lists the top level directories: `adaguc::datasets` when there is a [Dataset](Dataset.md) that is enabled and
    not hidden, and one for each [Dir](Dir.md) that is not hidden, by its name. They are in the order of the configuration.
    A Dataset or Dir with a name with slashes, like `mybucket/adaguc::data`, is listed in folders: `mybucket` is the top
    level directory, and `PATH=/mybucket` lists `adaguc::data`.
-   `PATH=/adaguc::datasets`, or the name of a Dataset, lists the datasets, each with the URL of its WMS: the `.xml` files
    in the directories of the Dataset elements, on disk or in a bucket.
-   `PATH=/<name of a Dir>[/<directory>]` lists a directory: its subdirectories, and the files that the server reads
    (`.nc`, `.nc4`, `.h5`, `.hdf5`, `.png`, `.json`, `.geojson`, `.csv` and Zarr stores, which are directories ending in
    `.zarr`), each file with the URL of its WMS. Hidden directories are left out. For a Dir on S3 it lists the bucket: the
    stores and the "directories" between the slashes of their keys.

The answer is JSON. A directory is not a leaf and has the path to list it with, a dataset or file is a leaf and has the
URL of its service in `adaguc`, to which `service=WMS&request=GetCapabilities` can be added:

```json
{"result": [
  {"path": "/adaguc::data/radar", "name": "radar", "leaf": false},
  {"path": "/adaguc::data/testdata.nc", "adaguc": "https://example.com/adagucserver?source=testdata.nc&", "name": "testdata.nc", "leaf": true}
]}
```

A path that does not exist gives exit code 32 (HTTP status 404), a request that is not understood or a path that leaves
the basedir gives exit code 33 (HTTP status 422), see
[EnvironmentVariablesAndExitCodes](../EnvironmentVariablesAndExitCodes.md).

The python server has this listing at `/autowms?request=getfiles&path=<path>`. It asks adaguc-server for it, so it lists
what is configured here. Its default configuration names the Dirs `adaguc::autowms` and `adaguc::data`.

Several buckets
---------------

Both the datasets and the data can be in a bucket. Each [S3Bucket](S3Bucket.md) is a top level directory of the listing,
with its own `adaguc::datasets`, the dataset configurations in the bucket, and `adaguc::data`, its Zarr stores:

```xml
<S3Bucket name="mybucket" location="https://s3.example.com/mybucket" configpath="config" datapath="data"/>
<S3Bucket name="otherbucket" location="https://s3.example.com/otherbucket" configpath="config" datapath="data"/>
```

-   The top level lists `mybucket` and `otherbucket`, next to the directories on disk when these are configured too.
-   Buckets can also be added with a file for each of them, named after the bucket, in the directory of a
    [S3BucketList](S3Bucket.md#a-directory-with-buckets): the folder `buckets` in the directory of the datasets.
-   A store is served with `source=mybucket/adaguc::data/<path of the store>`.
-   A dataset is served with the bucket in front, `dataset=mybucket/<name>`, so that buckets can have datasets with the
    same name. See [Dataset](Dataset.md#datasets-with-the-same-name-in-several-buckets).

A S3Bucket stands for a [Dataset](Dataset.md#datasets-in-a-bucket) named `mybucket/adaguc::datasets` and a
[Dir](Dir.md#a-directory-of-zarr-stores-on-s3) named `mybucket/adaguc::data`: a name with a slash puts a directory in a
folder of the listing.

Running it in public
--------------------

The listing shows the names of all datasets and of all files in the directories, to everyone who can reach it.

-   Mark what should not be listed with `hidden="true"` on its [Dataset](Dataset.md) or [Dir](Dir.md). It is still served
    with `dataset=` or `source=` to who knows the name, so this hides names and is not access control.
-   The python server only gives the listing at `/autowms`: `/wms`, `/wcs` and `/adagucserver` refuse
    `SERVICE=AUTOWMS`. Restrict or block `/autowms` in the proxy in front of the server to keep the listing private.
    adaguc-server run as CGI answers `SERVICE=AUTOWMS` on its own URL.
-   Set `EXTERNALADDRESS`: without it the links in the listing start with the host name that the client sent.
-   A path cannot leave the basedir of its Dir, also not through a symbolic link, and directories of which the name
    starts with a dot are not listed, also not when asked for.
-   A listing of a Dir or of datasets on S3 is one or more requests to the bucket for every request to the server, and
    so is every `source=` request for a store in it and every `dataset=` request for a dataset in it, also for one that
    does not exist. Nothing is cached. Limit the request rate
    in the proxy, or cache `/autowms` there.
-   A file in the directory of a [S3BucketList](S3Bucket.md#a-directory-with-buckets) makes the server connect to the
    address in it, for the requests for that bucket: only the administrator should be able to write there.
-   Error messages of `source=` requests name the file or store that could not be read, with its full path, or its URL
    for a store on S3: the client learns the address of the bucket. What S3 answered is only written to the log.

Using autoresource and serving OpenDAP
--------------------------------------

http://yourhost.com/adaguc.dataset.cgi/opendap/data/myfile.nc/testdata

1.  data/myfile.nc is the file identifier
2.  testdata is the variable in the netcdf file

-   [Dataset](Dataset.md) must be disabled in this case
-   See [OpenDAP](OpenDAP.md) for serving data with opendap.

