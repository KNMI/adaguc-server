Dimension (name,interval,default,units,quantizeperiod,quantizemethod,hidden,fixvalue,aslayers,type) <value>
=====================================================

Back to [Configuration](./Configuration.md)

-   name - The name of the dimension in the netcdf file
-   interval - Optional, the time resolution of the dataset in
    [ISO8601](ISO8601.md) format.
-   default - Defaults to "max". See details below
-   units - Override the units of the dimension
-   quantizeperiod - Optional, see below
-   quantizemethod - Optional, see below
-   hidden - Optional, hide this dimension from the GetCapabilities document
-   fixvalue - Optional, fix the value of the dimension. When elevation has a range from 0,10,20,30, you can fixate the value to 20 with fixvalue="20"
-   aslayers - Optional, advertise one layer per value of this dimension instead of the dimension itself. See [Dimension as layers](#dimension-as-layers)
-   type - Optional, see [EDR configuration](/doc/configuration/EDRConfiguration/EDR.md)
-   \<value\> - The name of the dimension in the WMS service

```xml
<Layer>
  <Dimension name="time" interval="P1D" default="2011-06-30T00:00:00Z">time</Dimension>
....
</Layer>
```

-   See [ISO8601](../info/ISO8601.md) for the time resolution specification

## Default value

Sets the default advertised in metadata and GetCapabilities.

- Can be a specific value, including a date string in [ISO8601](ISO8601.md) format.
- Can be `min` or `max` to select the first or last advertised value. Defaults to `max`.
- For time, `forecast_reference_time+PT1H` uses the default reference time plus an ISO8601 period.
  Use `forecast_reference_time+PT0H` for no offset. See the
  [example configuration](../../data/config/datasets/adaguc.tests.403_default_time_referenced_to_forecast_time.xml).
- `filetimedate` uses the file modification time as the time coordinate.

When a request omits an ordinary database dimension:

- `min` selects the lowest available value; `max` or an absent default selects the highest.
- Selection is limited to files matching the other selected coordinates, such as the requested forecast run.
- One value is selected for the whole request, not separately for each timestep. Some requested times may have no data.
- Explicit values, lists, ranges, or `*` bypass default selection. Fixed coordinates are applied before selecting defaults.

Literal defaults (e.g. `default="10"`) and reference-time expressions are currently advertised, but not applied when the dimension is omitted in a request.
In that case, the maximum is used. Omitted reference time has separate handling: it selects the latest run matching a selected single valid time, or the
latest run overall if no valid time is selected. It does not apply `default="min"`.


## Time quantization

Time values received in the URL as input can be rounded to more discrete
time periods. For example when noon, 12:03:53, is received as input, it
is possible to round this to 12:00:00. This enables the service to
respond to fuzzy time intervals.

* quantizeperiod - The time resolution to round to
* quantizemethod - Optional, can be either low, high and round,
defaults to round.
  * low - rounds down
  * high - rounds up
  * round - rounds to closest

Example with 5 minute quantization perdiod and method round:

```xml
<Dimension name="time" interval="PT5M" quantizeperiod="PT5M" quantizemethod="round" >time</Dimension>
```

This will convert the following inputs to internal dates:

-   2015-01-21T15:14:59Z --> 2015-01-21T15:15:00Z
-   2015-01-21T15:16:23Z --> 2015-01-21T15:15:00Z
-   2015-01-21T15:18:36Z --> 2015-01-21T15:20:00Z
-   2015-01-21T15:21:01Z --> 2015-01-21T15:20:00Z




## Dimension as layers

With `aslayers="true"` the Layer is split into one layer per distinct value of that dimension found in the database. Each generated layer
has the dimension fixed to its value (as with `fixvalue`) and hidden, so it does not appear as a `<Dimension>` in the GetCapabilities document.

This is useful when the dimension is used to distinguish separate products, for example runs of a trajectory model:

```xml
<Layer type="database">
  <Name>trajks</Name>
  <Title>trajks</Title>
  <FilePath filter="^.*json$">/data/adaguc-data/TRAJKS</FilePath>
  <Variable>features</Variable>
  <Dimension name="time" aslayers="true">time</Dimension>
  <Dimension name="elevation" default="max">elevation</Dimension>
</Layer>
```

With three runs in the database, GetCapabilities advertises three layers, each with only the elevation dimension:

- Name: the configured name with the value appended, e.g. `trajks_2026-11-12T080922Z`. In the value, colons are removed and every character
  other than a letter, a digit, `-` or `.` becomes `_`.
- Title: the configured title with the value appended, e.g. `trajks 2026-11-12T08:09:22Z`

The other dimensions of a generated layer only advertise the values of the files that match the fixed value. This applies to every
dimension configured with `fixvalue`.

[AdditionalLayers](AdditionalLayer.md) that have the same dimension show the same value as the generated layer they are added to:

- When the additional layer has `aslayers="true"` on that dimension itself, the generated layer uses the layer that the additional layer
  generates for the same value.
- Otherwise a hidden copy of the additional layer is made per value, with the dimension fixed to that value.

New values appear as new layers after the files are scanned. The configured layer itself is not advertised and cannot be requested.

Things to keep in mind:

- Only one Dimension per Layer can have `aslayers="true"`. When more are configured, only the first is used and the others behave as
  normal dimensions.
- The values are read from the database on every request to a dataset that has a Layer with an `aslayers` dimension, also for requests to
  the other layers of that dataset.
