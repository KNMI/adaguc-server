# Mark high and low pressure areas with H and L

- [Back to readme](./Readme.md)

The `highlowareadetector` data postprocessor finds the highs and lows in a pressure field. It draws an H or an L on each one. This tutorial uses the file `data/datasets/pressure-for-h-and-l-detection.nc`. The file comes with adaguc-server and holds sea level pressure in hPa over the North Atlantic and Europe.

## Prerequisites

Make sure adaguc-server is running. Follow the instructions at [Starting the adaguc-server with docker](../Running.md). The data file is already inside the docker image, so you do not need to download anything.

## Step 1: Configure a dataset

Create the file `$ADAGUC_DATASET_DIR/highlow.xml`:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<Configuration>
  <Style name="highlow_areas">
    <Legend>bluewhitered</Legend>
    <Min>990</Min>
    <Max>1030</Max>
    <!-- Find the highs and lows in the variable air-pressure-msl -->
    <DataPostProc algorithm="highlowareadetector" select="air-pressure-msl" />
    <!-- Lows get value 0 and highs value 2: draw an L or an H for them -->
    <Point min="0" max="1" pointstyle="point" discradius="0" dot="false" textoutlinecolor="#FFFFFF" fillcolor="#00000001" textcolor="#0000FF" fontsize="32" textformat=" L"/>
    <Point min="2" max="3" pointstyle="point" discradius="0" dot="false" textoutlinecolor="#FFFFFF" fillcolor="#00000001" textcolor="#FF0000" fontsize="32" textformat=" H"/>
    <!-- Isobars every 4 hPa -->
    <ContourLine width="1.3" linecolor="#606060" textcolor="#000000" textstrokecolor="#FFFFFF" textstrokewidth="3" textsize="11" textformatting="%2.0f" interval="4"/>
    <SmoothingFilter>4</SmoothingFilter>
    <RenderSettings interpolationmethod="bilinear"/>
    <ShadeInterval>2</ShadeInterval>
  </Style>

  <Layer type="database">
    <Name>air_pressure_at_sea_level</Name>
    <Title>High/Low pressure areas</Title>
    <Variable>air-pressure-msl</Variable>
    <FilePath filter="">{ADAGUC_PATH}data/datasets/pressure-for-h-and-l-detection.nc</FilePath>
    <Dimension name="time" units="ISO8601" default="min">time</Dimension>
    <Styles>highlow_areas</Styles>
  </Layer>
</Configuration>
```

## Step 2: Scan the dataset

```
docker exec -i -t my-adaguc-server scan.sh -d highlow
```

## Step 3: Request a map

Replace `https://yourhostname/` with the `EXTERNALADDRESS` from your `.env` file and open:

```
https://yourhostname/adaguc-server?DATASET=highlow&SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=air_pressure_at_sea_level&STYLES=highlow_areas&SRS=EPSG:4326&BBOX=-60,0,70,80&WIDTH=780&HEIGHT=480&FORMAT=image/png&TRANSPARENT=FALSE
```

You should get this image:

<img border="1" src="../../tests/expectedoutputs/TestDataPostProcessor/test_datapostprocessor_highlowareadetector_getmap.png" width="780">

## Step 4: Choose which highs and lows are shown

By default, a high or low is only marked when it is clearly away from the average pressure:
- The average is the average of all highs and lows that were found.
- The distance from the average is 1% of that average, about 10 hPa.

Lows must lie below the average by at least that distance, and highs above it.

Set your own average with attribute `b` and your own distance with attribute `c`. For example, to mark every low of 1012 hPa or lower and every high of 1014 hPa or higher:

```xml
<DataPostProc algorithm="highlowareadetector" select="air-pressure-msl" b="1013" c="1" />
```

Scan again (step 2) and request the map. More, weaker highs and lows are now marked:

<img border="1" src="../../tests/expectedoutputs/TestDataPostProcessor/test_datapostprocessor_highlowareadetector_average_and_distance_getmap.png" width="700">

The second image is drawn in EPSG:3857; the test dataset `adaguc.tests.highandlowdetection` contains both styles.

## Attributes

| Attribute | Meaning | Default |
|---|---|---|
| `select` | The variable to look for highs and lows in. It must be a float variable. | (required) |
| `a` | Spacing between the starting points of the search, in grid cells. Smaller finds more, but is slower. | `10` |
| `b` | The average: lows must lie below it, highs above it. | Average of all highs and lows found |
| `c` | How far from `b` a high or low must be to get an H or L. | 1% of `b` |

## How it works

1. The field is smoothed over 16 grid cells in every direction, so small bumps are not found as highs or lows. On a global grid the smoothing wraps around in longitude.
2. From starting points spread over the grid, the detector walks downhill to a low and uphill to a high.
3. A walk that ends on the edge of the grid is dropped: its high or low lies outside the grid.
4. Walks that end within 48 grid cells of each other are counted as one high or low; the strongest one is kept.
5. Highs and lows too close to the average are dropped, see step 4.
6. Each remaining high or low is moved to the lowest or highest spot of the field smoothed over only 4 grid cells. This is where the map shows it, so the H or L lands in the middle of the innermost isobar.

See also [DataPostProc](../configuration/DataPostProc.md).
