S3Bucket (name, location, configpath, datapath, region, hidden) and S3BucketList (location)
===========================================================================================

Back to [Configuration](./Configuration.md)

A S3Bucket is a bucket on S3 with dataset configurations and Zarr stores. Its datasets are served with
`dataset=<name of the bucket>/<dataset>`, its stores with `source=`, and AutoWMS lists the bucket as a top level directory
with `adaguc::datasets` and `adaguc::data` in it.

```xml
<S3Bucket name="mybucket" location="https://s3.example.com/mybucket" configpath="config" datapath="data"/>
```

-   name - The name of the bucket in the listing of AutoWMS and in `dataset=` and `source=`. It is not used in a file of a
    S3BucketList: that bucket is named after its file, `mybucket` for `mybucket.xml`.
-   location - The URL of the bucket, `https://<host>[:<port>]/<bucket>`, or of a path in it. It can also be http, for an
    endpoint without TLS.
-   configpath - Optional, the path in the bucket with the dataset configurations, `config` when it is left out. These are
    the `.xml` files directly in it, see [Dataset](Dataset.md#datasets-in-a-bucket). With `configpath=""` the bucket has
    no datasets.
-   datapath - Optional, the path in the bucket with the Zarr stores, `data` when it is left out. See
    [Dir](Dir.md#a-directory-of-zarr-stores-on-s3). With `datapath=""` the bucket has no data. The stores are only served
    when [AutoResource](AutoResource.md) is enabled.
-   region - Optional, the region that requests to the bucket are signed for. Without it that is `AWS_REGION`, see
    [FilePath](FilePath.md#zarr-stores), where the credentials are described too.
-   hidden - Optional. Set to "true" to leave the bucket out of the listing of AutoWMS. Its datasets and stores are still
    served to who knows their names.

A directory with buckets
------------------------

Buckets are added without changing the configuration of the server with a S3BucketList: a directory with a small
configuration file for each bucket, named after the bucket. That directory is the folder `buckets` in the directory of
the datasets:

```xml
<S3BucketList location="{ADAGUC_DATASET_DIR}/buckets"/>
```

-   location - The directory. `{ADAGUC_DATASET_DIR}` is the environment variable `ADAGUC_DATASET_DIR`, the directory of
    the datasets: `/data/adaguc-datasets/buckets` in the Docker image. A directory that does not exist has no buckets.

Every `.xml` file in that directory is a configuration file with one S3Bucket, and the name of the file is the name of
the bucket. This is the bucket `mybucket`, in `/data/adaguc-datasets/buckets/mybucket.xml`:

```xml
<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
  <S3Bucket location="https://s3.example.com/mybucket" configpath="config" datapath="data"/>
</Configuration>
```

-   The files in `buckets` are not datasets: only the `.xml` files directly in the directory of the datasets are, so a
    bucket and a dataset can have the same name.
-   The name of the file, without `.xml`, has letters, digits and `_ - : .` and does not start with a dot. Other files are
    left out.
-   Only the first S3Bucket of a file is read, and a `name` in it is not used: such a file cannot change anything else of
    the server. A file that cannot be read is left out, with a warning in the log.
-   A request for `dataset=mybucket/<name>`, for `source=mybucket/adaguc::data/<path>` or for a listing in `mybucket` reads
    only `mybucket.xml`, and a request that is not about a bucket reads none of these files: the number of buckets does
    not make requests slower. All files are read for the top level listing of AutoWMS, for all datasets (`scan.sh -d "*"`
    and the layer metadata), and for a `dataset=` without bucket that is not in a Dataset of the configuration.
-   A bucket is added, changed or removed by its file, and that holds from the next request on.
-   Who can write a file in the directory decides where the server connects to, with the S3 credentials of the server:
    only the administrator should be able to. That is the same as for the datasets next to it.
-   S3Bucket and S3BucketList belong in the main configuration of the server, not in that of a dataset or an include.
-   The configuration of the python server and of the Docker image has this S3BucketList. Another directory is set with
    its location.

What a bucket gives
-------------------

For the bucket `mybucket` above:

-   AutoWMS lists `mybucket` as a top level directory, with `adaguc::datasets` (the datasets in `config/`) and
    `adaguc::data` (the Zarr stores in `data/`, and the directories that lead to them). See
    [AutoResource](AutoResource.md#listing-what-can-be-served-autowms).
-   A dataset `radar.xml` in `config/` is served with `dataset=mybucket/radar`. Buckets can have datasets with the same
    name. See [Dataset](Dataset.md#datasets-with-the-same-name-in-several-buckets) for how `dataset=radar` without the
    bucket is found.
-   A store is served with `source=mybucket/adaguc::data/<path of the store>`.
-   `scripts/scan.sh -d mybucket/radar.xml` scans the dataset, and `scan.sh -l` and `scan.sh -d "*"` include the datasets
    of all buckets.
-   The python server has the EDR service of the bucket at `/mybucket/edr/`, with the name of the bucket before `/edr/`:
    `/mybucket/edr/collections` lists the datasets of the bucket that have EDR enabled, by their name without the bucket,
    and all its links stay in `/mybucket/edr/`. `/edr/` has the datasets that are not in a bucket. See
    [Configure_EDR_service](../tutorials/Configure_EDR_service.md). The name of a bucket for EDR has letters, digits and
    `_.:-` only.

A S3Bucket stands for a [Dataset](Dataset.md) with the name `mybucket/adaguc::datasets` and a [Dir](Dir.md) with the name
`mybucket/adaguc::data`. These can also be configured themselves, for a bucket with another layout.
