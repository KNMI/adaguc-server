Dir (basedir,prefix,name,hidden)
================================

Back to [Configuration](./Configuration.md)

A directory with files that can be served on the fly, with `source=<file>`. It is a directory on disk, or a directory of
Zarr stores on S3.

-   basedir - The server cannot read outside this path, but can only
    descend. The server is locked into this path. Realpath is used for
    checks, symbolic links are not followed.
-   prefix - The part that will be removed from the path for external
    presentation.
-   name - Optional, the name of the directory in the listing of AutoWMS, see [AutoResource](AutoResource.md). Without it
    that is the last part of the basedir. A name with slashes puts the directory in folders: `mybucket/adaguc::data` is
    listed as `adaguc::data` in the top level directory `mybucket`.
-   hidden - Optional. Set to "true" to leave this directory out of the listing of AutoWMS: its files can still be
    served with `source=<file>`, by who knows their names.

Multiple Dir elements are allowed. A file is looked for in each of them, in the order of the configuration.

For example:
```xml
<AutoResource enableautoopendap="false" enablelocalfile="true" >
  <Dir basedir="/data/sdpkdc/" prefix="/data/sdpkdc/"/>
  <Dir name="omi" basedir="/data/satellite/omi/" prefix="/data/satellite/omi/"/>
</AutoResource>
```

A directory of Zarr stores on S3
--------------------------------

When the basedir is the URL of a directory of Zarr stores on S3, the stores below it can be served with
`source=<name of the Dir>/<path of the store>`, for example `source=radar/2024/05/RAD_202405280000.zarr`. The URL is
written like the [FilePath](FilePath.md#zarr-stores) of such a directory: it ends in a slash, and has `s3` in the mode of
its fragment. A prefix is not used.

```xml
<AutoResource enableautoopendap="false" enablelocalfile="true" >
  <Dir name="radar" basedir="https://s3.example.com/radar/timesteps/#mode=zarr,s3"/>
</AutoResource>
```

-   The name in front tells directories apart that have stores at the same path, like several buckets. The whole name is
    used, also when it has slashes: `source=mybucket/adaguc::data/2024/05/RAD_202405280000.zarr`.
-   Without a name the store is given by its path only: `source=2024/05/RAD_202405280000.zarr`.

-   The server cannot read outside this directory of the bucket: a store is a path below it that ends in `.zarr`.
-   The credentials and the region are those of the Zarr reader, see [FilePath](FilePath.md#zarr-stores).
-   A store in a directory without name is looked for on S3 after the directories on disk. With one such directory it is
    opened there. With more of them the server first asks each one whether it has the store, which takes one or two
    requests per directory.

-   See [AutoResource](AutoResource.md)

