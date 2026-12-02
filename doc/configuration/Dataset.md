Dataset (enabled, location, hidden, name)
=========================================

Back to [Configuration](./Configuration.md)

-   enabled - Set to "true" to enable this feature
-   location - A directory where dataset configuration files are located. It can be a directory in a bucket on S3, see
    below.
-   hidden - Optional. Set to "true" to leave the datasets of this directory out of the listing of AutoWMS, see
    [AutoResource](AutoResource.md). They can still be used with dataset=<name>.
-   name - Optional, the name of the directory with these datasets in the listing of AutoWMS. Without it they are listed
    in `adaguc::datasets`, together with those of the other Dataset elements without name. A name with slashes puts the
    directory in folders: `mybucket/adaguc::datasets` is listed as `adaguc::datasets` in the top level directory
    `mybucket`. The datasets of a Dataset in a folder are named with the folder in front, `dataset=mybucket/<name>`, see
    below.
-   Note that the DATASET identifier from the URL is escaped, the ':'
    and '/' characters become '_' on the filesystem. The .xml extension
    will be appended by the server.

Dataset can be used to point to a part of a configuration file which
will be included in the main configuration file. This is useful for
configuring new services with small configuration files. The
configuration files can be loaded by setting the dataset=<name>
key value pair in the url.

```xml
<Dataset enabled="true" location="/data/services/config/datasets"/>
```

And URL:
`service=WMS&dataset=8f0ca2cf-3266-40ca-8d5f-372986645286&request=...`
will load additional configuration file
`/data/services/config/datasets/8f0ca2cf-3266-40ca-8d5f-372986645286.xml`

-   See also [AutoResource](AutoResource.md) for serving files
-   This is applied in INSPIRE view services, as described in
    \[\[Configuration_of_an_INSPIRE_View_Service\]\]

Datasets in a bucket
--------------------

The location can be the URL of a directory in a bucket on S3. It is written like the [FilePath](FilePath.md#zarr-stores)
of a directory of Zarr stores: it ends in a slash, and has `s3` in the mode of its fragment.

```xml
<Dataset enabled="true" location="https://s3.example.com/mybucket/config/#mode=s3"/>
```

-   `dataset=<name>` reads `<name>.xml` from that directory, with one request to the bucket for every request to the
    server. Scanning (`--updatedb`) and `--updatelayermetadata` read the datasets from the bucket as well.
-   Only files directly in the directory are datasets: the name of a dataset has letters, digits and `_-.` only.
-   A dataset can include other configuration files from the bucket, with the URL of the file:
    `<Include location="https://s3.example.com/mybucket/config/includes/styles.xml#mode=s3"/>`. An include with
    `{ADAGUC_DATASET_DIR}` is still read from disk.
-   With several Dataset elements a dataset is looked for in each of them, in the order of the configuration. Put a
    directory on disk before one in a bucket to save the request for the datasets that are on disk.
-   The credentials and the region are those of the Zarr reader, see [FilePath](FilePath.md#zarr-stores).
-   AutoWMS lists the datasets of the bucket in `adaguc::datasets`, or in the directory of the `name` of the Dataset, see
    [AutoResource](AutoResource.md#several-buckets).
-   `scripts/scan.sh -d <name>` scans a dataset from a bucket like one on disk, and `scan.sh -d "*"` and `scan.sh -l` go
    through the datasets of all Dataset elements (`adagucserver --listdatasets --config <configuration>`). A name with a
    dot in it is given with its extension: `scan.sh -d my.dataset.xml`.
-   The OGC API Features of the python server still reads `ADAGUC_DATASET_DIR` on disk.

Datasets with the same name in several buckets
----------------------------------------------

The datasets of a [S3Bucket](S3Bucket.md) are named with the name of the bucket in front, `dataset=mybucket/radar`. That
holds for every Dataset in a folder, one with a `name` with a slash, which is what a S3Bucket stands for. With

```xml
<Dataset name="mybucket/adaguc::datasets" enabled="true" location="https://s3.example.com/mybucket/config/#mode=s3"/>
<Dataset name="otherbucket/adaguc::datasets" enabled="true" location="https://s3.example.com/otherbucket/config/#mode=s3"/>
```

`dataset=mybucket/radar` is `radar.xml` of the first bucket and `dataset=otherbucket/radar` that of the second. The folder
is the name without its last part.

-   AutoWMS gives these names in the links of the datasets it lists.
-   `dataset=mybucket/radar` is a dataset of its own, with its own layer metadata: scan it under that name, with
    `scan.sh -d mybucket/radar.xml`. `scan.sh -d "*"` does that for all datasets.
-   `dataset=radar` without folder still works: it is read from the first Dataset that has it, in the order of the
    configuration, and is another dataset than `mybucket/radar` for the layer metadata. The files of a layer are scanned
    once for both.

Using DATASET includes and serving OpenDAP
------------------------------------------

`http://yourhost/opendap/8f0ca2cf-3266-40ca-8d5f-372986645286/testdata`

- or -
  
`http://yourhost/opendap/8f0ca2cf-3266-40ca-8d5f-372986645286/`

1.  8f0ca2cf-3266-40ca-8d5f-372986645286 is the dataset identifier
2.  testdata is the variable in the netcdf file, can be left blank. When
    blank the first layer with type database is used.

-   [AutoResource](AutoResource.md) must be disabled in this case
-   See [OpenDAP](OpenDAP.md) for serving data with opendap.

