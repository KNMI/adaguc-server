# Serve NetCDF files on S3 with kerchunk references

- [Back to readme](./Readme.md)
- [Reference: NetCDF files on S3 with kerchunk references](../info/kerchunk.md)

In this tutorial you make a WMS layer of NetCDF files that stay where they are on S3. You don't download or convert them.
For each NetCDF file you write a small kerchunk reference file, put the reference files in an S3 bucket, and point
adaguc-server at the bucket. adaguc-server lists the bucket and adds a time step for every reference file. To draw a map,
it reads only the parts of the NetCDF file that it needs, with HTTP range requests.

The example data is TG1, the interpolated daily mean temperature of the Netherlands by KNMI: one NetCDF3 file per day in a
public bucket, readable without credentials:

```
https://objectstore.surf.nl/cloud-nes-benchmarks/knmi/Tg1/5/raw/20250101/INTER_OPER_R___TG1_____L3__20250101T000000_20250102T000000_0006.nc
```

You can't write to that bucket, so the reference files go in a bucket of your own. The data stays in the TG1 bucket.

```
 your bucket                                   TG1 bucket (read only)
 my-references/tg1/                            cloud-nes-benchmarks/knmi/Tg1/5/raw/
   ...20250101..._0006.nc.kerchunk.json  ───►    20250101/...20250101..._0006.nc
   ...20250102..._0006.nc.kerchunk.json  ───►    20250102/...20250102..._0006.nc
```

## Prerequisites

- adaguc-server running with docker compose, see [Running adaguc-server with docker](../Running.md). The image needs
  kerchunk support. If the `knmiadaguc/adaguc-server` image you run does not have it yet, build the image from this
  repository: in `Docker/docker-compose.yml`, replace `image: knmiadaguc/adaguc-server` with the `build:` section below
  it, and run `docker compose up -d --build`.
- An S3 bucket you can write to, and the [AWS command line interface](https://aws.amazon.com/cli/) (`aws`). With no
  bucket at hand, start one on your own machine as shown in [Step 3](#step-3-put-the-reference-files-in-a-bucket).
- Python 3.10 or newer.

## Step 1: Look at a NetCDF file

Every reference file describes one NetCDF file, so it helps to know what is in the files. Read the header of one day:

```bash
curl -s -o tg1_20250101.nc "https://objectstore.surf.nl/cloud-nes-benchmarks/knmi/Tg1/5/raw/20250101/INTER_OPER_R___TG1_____L3__20250101T000000_20250102T000000_0006.nc"
ncdump -h tg1_20250101.nc
```

```
dimensions:
	x = 300 ;
	y = 350 ;
	time = 1 ;
variables:
	double x(x) ;
	double y(y) ;
	float lon(y, x) ;
	float lat(y, x) ;
	double time(time) ;
		time:units = "seconds since 1950-01-01 0:0:0" ;
	float prediction(time, y, x) ;
		prediction:units = "degrees Celsius" ;
		prediction:_FillValue = -9999.f ;
	...
	char projection ;
		projection:proj4_params = "+proj=sterea +lat_0=52.15616055555555 ... +units=m +no_defs" ;
```

Each file has one time step. The temperature is in `prediction`, on a 300 by 350 grid in the Dutch national projection.
The file is 2 MB; a map of one day reads the 420 kB of `prediction` and nothing else.

You don't need this file for the next steps. Delete it if you like.

## Step 2: Write the reference files

Make a Python environment with kerchunk:

```bash
python3 -m venv kerchunk-env
kerchunk-env/bin/pip install kerchunk aiohttp scipy
```

Save this script as `make_references.py`. It writes one reference file per day into the directory `references`:

```python
"""Writes a kerchunk reference file for each day of TG1 data between two dates."""

import base64
import datetime
import json
import sys

import kerchunk.netCDF3
import kerchunk.utils

SOURCE = "https://objectstore.surf.nl/cloud-nes-benchmarks/knmi/Tg1/5/raw"


def tg1_url(day):
    start, end = day.strftime("%Y%m%d"), (day + datetime.timedelta(days=1)).strftime("%Y%m%d")
    return f"{SOURCE}/{start}/INTER_OPER_R___TG1_____L3__{start}T000000_{end}T000000_0006.nc"


def to_json(refs):
    """Inlined data is bytes: text stays text, the rest is written as base64"""
    out = {}
    for key, value in refs.items():
        if isinstance(value, bytes):
            try:
                value = value.decode("ascii")
            except UnicodeDecodeError:
                value = "base64:" + base64.b64encode(value).decode()
        out[key] = value
    return {"version": 1, "refs": out}


first, last = (datetime.date.fromisoformat(arg) for arg in sys.argv[1:3])
day = first
while day <= last:
    url = tg1_url(day)
    # inline_threshold=0: these files have scalar variables (iso_dataset, product, projection) that kerchunk cannot inline
    references = kerchunk.netCDF3.NetCDF3ToZarr(url, inline_threshold=0).translate()
    # Put the coordinates and the time in the reference file, so that a scan reads nothing else
    references = to_json(kerchunk.utils.inline_array(references, threshold=0, names=["x", "y", "time"]))
    name = url.rsplit("/", 1)[1] + ".kerchunk.json"
    with open(f"references/{name}", "w") as file:
        json.dump(references, file)
    print("Wrote", name)
    day += datetime.timedelta(days=1)
```

Run it for the first five days of 2025:

```bash
mkdir -p references
kerchunk-env/bin/python make_references.py 2025-01-01 2025-01-05
```

kerchunk reads only the header of each NetCDF file, so this takes a few seconds. Each reference file is about 14 kB. It
holds the variables and their attributes, the `x`, `y` and `time` values themselves, and for the other variables where
their data is:

```json
"prediction/0.0.0": ["https://objectstore.surf.nl/cloud-nes-benchmarks/knmi/Tg1/5/raw/20250101/INTER_OPER_R___TG1_____L3__20250101T000000_20250102T000000_0006.nc", 849772, 420000]
```

That is the URL of the NetCDF file, the offset of `prediction` in it, and its length in bytes.

Two choices in the script matter for adaguc-server:

- **The coordinates and the time are stored in the reference file.** A scan then reads only the reference file, one
  request per day, and never touches the NetCDF file. Without this, every scan also fetches `x`, `y` and `time` from each
  NetCDF file.
- **The reference files hold the full `https://` URL of each NetCDF file.** adaguc-server can then keep the reference
  files somewhere other than the data. Any other tool that reads kerchunk references (fsspec, xarray) can use the same files.

## Step 3: Put the reference files in a bucket

Copy the reference files to a prefix of their own in your bucket. Here the bucket is `my-references`, the prefix is
`tg1/`, and the S3 endpoint is `https://s3.example.com`:

```bash
export AWS_ACCESS_KEY_ID=...  AWS_SECRET_ACCESS_KEY=...
aws --endpoint-url https://s3.example.com s3 cp references/ s3://my-references/tg1/ --recursive
aws --endpoint-url https://s3.example.com s3 ls s3://my-references/tg1/
```

Keep the reference files apart from other objects. adaguc-server lists everything below the prefix, at 1000 objects per
request.

### No bucket at hand?

Run an S3 server next to adaguc-server, in the same docker network, with [versitygw](https://github.com/versity/versitygw):

```bash
# The network of the docker compose setup, for example docker_adaguc-network
ADAGUC_NETWORK=$(docker network ls --format '{{.Name}}' | grep adaguc-network)
mkdir -p $HOME/my-s3/data $HOME/my-s3/meta
docker run -d --name my-s3 --network $ADAGUC_NETWORK -p 127.0.0.1:7070:7070 \
  -e ROOT_ACCESS_KEY=tutorialkey -e ROOT_SECRET_KEY=tutorialsecret \
  -v $HOME/my-s3/data:/data -v $HOME/my-s3/meta:/meta \
  versity/versitygw:v1.11.0 --port :7070 posix --sidecar /meta /data

export AWS_ACCESS_KEY_ID=tutorialkey AWS_SECRET_ACCESS_KEY=tutorialsecret AWS_REGION=us-east-1
aws --endpoint-url http://127.0.0.1:7070 s3 mb s3://my-references
aws --endpoint-url http://127.0.0.1:7070 s3 cp references/ s3://my-references/tg1/ --recursive
```

Your machine reaches this server at `http://127.0.0.1:7070`. adaguc-server reaches it at `http://my-s3:7070`. Use
`http://my-s3:7070` wherever this tutorial says `https://s3.example.com`, and the key and secret above as credentials.

## Step 4: Give adaguc-server the credentials

adaguc-server signs its requests to S3 with the credentials in its environment. Add them to the `.env` file in the
`Docker` directory. The docker compose setup passes this file to the adaguc-server container:

```bash
AWS_ACCESS_KEY_ID=...
AWS_SECRET_ACCESS_KEY=...
AWS_REGION=us-east-1
```

Restart to apply them:

```bash
docker compose up -d
```

adaguc-server only sends these credentials to the S3 endpoint of the bucket. The NetCDF files are on
`objectstore.surf.nl`, another host, so they are read without credentials. That works because the TG1 bucket is public.

A public bucket of reference files needs no credentials at all. Skip this step then. On AWS ECS or EKS, give the task
or pod a role that may read the bucket instead: adaguc-server then uses the credentials of that role, without keys in
the `.env` file.

## Step 5: Configure the dataset

Create the file `$ADAGUC_DATASET_DIR/tg1.xml`:

```xml
<?xml version="1.0" encoding="UTF-8" ?>
<Configuration>
  <Style name="tg1_temperature">
    <Legend fixedclasses="true" tickinterval="2">bluewhitered</Legend>
    <Min>-10</Min>
    <Max>10</Max>
    <RenderMethod>generic</RenderMethod>
  </Style>

  <Layer type="database">
    <Name>tg1</Name>
    <Title>Daily mean temperature (TG1)</Title>
    <Variable>prediction</Variable>
    <FilePath filter="^.*\.kerchunk\.json$">https://s3.example.com/my-references/tg1/#mode=kerchunk,s3</FilePath>
    <Styles>tg1_temperature</Styles>
    <Dimension name="time" units="ISO8601" interval="P1D" default="max">time</Dimension>
  </Layer>
</Configuration>
```

The `FilePath` is where it happens:

- `https://s3.example.com/my-references/tg1/` is endpoint, bucket and prefix, in this order: bucket and prefix in the
  path, not in the host name. The slash at the end makes it a directory, which adaguc-server lists.
- `#mode=kerchunk,s3` tells adaguc-server that the objects are kerchunk reference files and that the location is on S3.
- `filter` selects the objects to scan by their name.
- `Variable` is the variable in the NetCDF file, as you saw in Step 1.

## Step 6: Scan the dataset

```bash
docker exec -i -t my-adaguc-server scan.sh -d tg1
```

adaguc-server lists `my-references/tg1/` and scans each reference file:

```
Scan https://s3.example.com/my-references/tg1/INTER_OPER_R___TG1_____L3__20250101T000000_20250102T000000_0006.nc.kerchunk.json#mode=kerchunk,s3
...
```

The scan reads the five reference files and nothing from the TG1 bucket, because `time`, `x` and `y` are in the reference files.

## Step 7: Look at the map

The layer now has five days:

```
https://<your hostname>/wms?DATASET=tg1&SERVICE=WMS&REQUEST=GetCapabilities&VERSION=1.3.0
```

```xml
<Dimension name="time" units="ISO8601" default="2025-01-05T00:00:00Z" ...>2025-01-01T00:00:00Z/2025-01-05T00:00:00Z/P1D</Dimension>
```

Request a map of 4 January with the outline of the country:

```
https://<your hostname>/wms?DATASET=tg1&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=tg1,overlay&WIDTH=500&HEIGHT=560&CRS=EPSG:3857&BBOX=320000,6550000,860000,7120000&STYLES=&FORMAT=image/png&TIME=2025-01-04T00:00:00Z
```

![TG1 for 4 January 2025, read through a kerchunk reference file](kerchunk_tg1_map.png)

For this map adaguc-server reads the reference file from your bucket, then the 420 kB of `prediction` from the NetCDF
file, with a range request to the TG1 bucket.

Ask for the value at De Bilt on 1 January:

```
https://<your hostname>/wms?DATASET=tg1&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetFeatureInfo&LAYERS=tg1&QUERY_LAYERS=tg1&CRS=EPSG:4326&BBOX=52.0,5.0,52.2,5.4&WIDTH=100&HEIGHT=50&I=45&J=25&INFO_FORMAT=application/json&TIME=2025-01-01T00:00:00Z
```

```json
"data":{"2025-01-01T00:00:00Z":"7.742059"}
```

That is the same value as `prediction` has in the NetCDF file you downloaded in Step 1.

To see the layer in the viewer, open `https://<your hostname>/viewer/#addlayer('https://<your hostname>/wms?DATASET=tg1&','tg1')`.

## Step 8: Add new days

A new day of data means one new reference file. Write it, upload it and scan only that file:

```bash
kerchunk-env/bin/python make_references.py 2025-01-06 2025-01-06
NAME=INTER_OPER_R___TG1_____L3__20250106T000000_20250107T000000_0006.nc.kerchunk.json
aws --endpoint-url https://s3.example.com s3 cp references/$NAME s3://my-references/tg1/
docker exec -i -t my-adaguc-server scan.sh -f "https://s3.example.com/my-references/tg1/$NAME#mode=kerchunk,s3"
```

`scan.sh -f` adds this one file without listing the bucket. It stays fast when the bucket holds years of reference files.
The time dimension now ends at `2025-01-06T00:00:00Z`.

A full scan with `scan.sh -d tg1` lists the bucket and brings the layer in line with it:

- reference files that are new are added;
- reference files that were uploaded again are scanned again;
- reference files that were deleted from the bucket are removed from the layer.

Delete the reference file of 1 January from the bucket and run `scan.sh -d tg1`. The time dimension then starts at
`2025-01-02T00:00:00Z`.

## Troubleshooting

| You see | Check |
| ------- | ----- |
| The scan stops with `unable to list the S3 bucket` | The line above it in the output names the bucket and what it answered. Check the endpoint, bucket and credentials. Is the URL in `FilePath` path style (`https://endpoint/bucket/prefix/`) and does it end in a slash? |
| The layer has no time steps | Does `filter` match the names of the reference files? Without `filter`, names ending in `.json` match. |
| A map gives `Unable to read from the object store`, for example with HTTP status 403 or 404 | The log of adaguc-server names the URL that failed. Can the NetCDF files be read? Try the URL from the reference file with `curl -r 0-99 -o /dev/null -w '%{http_code}\n' <url>`: it should print 206. |
| Wrong values after a NetCDF file was replaced | Write and upload its reference file again. The offsets in a reference file are only valid for the file it was made from. |

## What next

- Your own NetCDF4 files: use `kerchunk.hdf.SingleHdf5ToZarr` instead of `kerchunk.netCDF3.NetCDF3ToZarr`, or VirtualiZarr.
  See [Writing reference files](../info/kerchunk.md#writing-reference-files).
- NetCDF files in a private bucket: put `s3://bucket/key` URLs in the reference files, and keep the reference files in
  the same S3 endpoint, so that adaguc-server signs the requests for the data too.
- The reference files on disk instead of in a bucket: point `FilePath` at the directory, as for NetCDF files. A request
  then reads only the data from S3.
- All settings and what is supported: [NetCDF files on S3 with kerchunk references](../info/kerchunk.md).
