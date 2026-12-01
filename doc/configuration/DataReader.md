DataReader (useendtime, mode) <value>
=====================================

Back to [Configuration](./Configuration.md)

Selects the reader for the files of a Layer. Without a DataReader the reader is chosen by the file extension: `.h5` files are
read as KNMI HDF5, `.nc` files as NetCDF, `.geojson`/`.json` as GeoJSON, `.png` as PNG and `.csv` as CSV.

-   `<value>` - The reader: `HDF5`, `GEOJSON`, `PNG` or `CSV`
-   useendtime - Optional, for `HDF5`. When `true`, the time of a KNMI HDF5 file is its end time
    (`overview:product_datetime_end`) instead of its start time (`overview:product_datetime_start`).
-   mode - Optional, for `HDF5`. With `grid`, KNMI HDF5 lightning (LGT) files are read as grids instead of lightning flashes,
    see below.

KNMI HDF5 lightning (LGT) files
-------------------------------

KNMI HDF5 lightning files, like `LGT_NL25_LAM_05M_YYYYMMDDHHMM.h5`, contain the discharges of a five minute interval and
grids with the number of discharges per 1x1 km pixel.

By default these files are read as lightning flashes, point data with one point per flash. The discharges are grouped into
flashes: a discharge at most 1 second and 10 km from a discharge of a flash belongs to that flash. A flash is placed at the
middle of its first and last discharge. The variables are:

-   `discharge1.event_type` - 4 (ground flash) when the flash has a ground stroke (4) or return stroke (5), otherwise 0
    (cloud flash)
-   `discharge1.number_of_discharges` - The number of discharges in the flash
-   `discharge1.time_offset` - The time of the first discharge, in seconds since the start of the interval
-   `discharge1.current`, `discharge1.number_stations`, ... - The values of the first ground stroke of the flash, or else
    of its first discharge

With `mode="grid"` the same files are read as grids:

-   `image1.image_data` - The number of discharges per 1x1 km pixel
-   `image2.image_data` - The number of ground and return strokes (cloud to ground) per 1x1 km pixel

Layers with flashes and layers with grids of the same files can be combined in one request. Autowms (`source=`) lists both.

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
