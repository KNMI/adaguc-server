DataReader (useendtime, mode) <value>
=====================================

Back to [Configuration](./Configuration.md)

Selects the reader for the files of a Layer. Without a DataReader the reader is chosen by the file extension: `.h5` files are
read as KNMI HDF5, `.nc` files as NetCDF, `.geojson`/`.json` as GeoJSON, `.png` as PNG, `.csv` as CSV and `.kerchunk.json`
files as [kerchunk references](../info/kerchunk.md).

-   `<value>` - The reader: `HDF5`, `GEOJSON`, `PNG`, `CSV` or `KERCHUNK`
-   useendtime - Optional, for `HDF5`. When `true`, the time of a KNMI HDF5 file is its end time
    (`overview:product_datetime_end`) instead of its start time (`overview:product_datetime_start`).
-   mode - Optional, for `HDF5`. With `grid`, KNMI HDF5 lightning (LGT) files are read as grids instead of lightning events,
    see below.

KNMI HDF5 lightning (LGT) files
-------------------------------

KNMI HDF5 lightning files, like `LGT_NL25_LAM_05M_YYYYMMDDHHMM.h5`, contain the discharges of a five minute interval and
grids with the number of discharges per 1x1 km pixel.

By default these files are read as lightning events, point data with one point per event. The discharges are converted to
events like KNMI's `sesarpcp_lgt.py`: every ground stroke (event type 4) or return stroke (5) is a cloud to ground event and
every cloud to cloud discharge (13) a cloud to cloud event, at the position of the discharge. An old format cloud to cloud
discharge, a start (1), continuations (2) and an end (3), is one cloud to cloud event at the middle of its start and end,
an end without a start a cloud to cloud event at that discharge. Isolated events (0) and unknown event types are skipped.
The variables are:

-   `discharge1.event_type` - 1 (cloud to cloud) or 2 (cloud to ground)
-   `discharge1.number_of_discharges` - The number of discharges in the event
-   `discharge1.time_offset` - The time of the event, in seconds since the start of the interval (for an old format cloud
    to cloud discharge the middle of its start and end)
-   `discharge1.current`, `discharge1.number_stations`, ... - The values of the discharge, or for an old format cloud to
    cloud discharge those of its start

With `mode="grid"` the same files are read as grids:

-   `image1.image_data` - The number of discharges per 1x1 km pixel
-   `image2.image_data` - The number of ground and return strokes (cloud to ground) per 1x1 km pixel

Layers with events and layers with grids of the same files can be combined in one request. Autowms (`source=`) lists both.

```xml
<Layer type="database">
  <Name>lightning</Name>
  <Variable>discharge1.event_type</Variable>
  <FilePath filter="^LGT_NL25_LAM_05M_.*\.h5$">{ADAGUC_DATA_DIR}/lgt/</FilePath>
  <Dimension name="time" interval="PT5M">time</Dimension>
</Layer>

<Layer type="database">
  <Name>lightning_count_all</Name>
  <DataReader mode="grid">HDF5</DataReader>
  <Variable>image1.image_data</Variable>
  <FilePath filter="^LGT_NL25_LAM_05M_.*\.h5$">{ADAGUC_DATA_DIR}/lgt/</FilePath>
  <Dimension name="time" interval="PT5M">time</Dimension>
</Layer>
```

See [LGT_NL25_LAM_05M.xml](../../data/config/datasets/LGT_NL25_LAM_05M.xml) for a complete dataset with styles.
