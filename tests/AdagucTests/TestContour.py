import os
import pytest
from adaguc.AdagucTestTools import AdagucTestTools
from conftest import (
    make_adaguc_env,
    run_adaguc_and_compare_image,
    update_db,
)

ADAGUC_PATH = os.environ["ADAGUC_PATH"]


class TestContour:
    testresultspath = "testresults/TestContour/"
    expectedoutputsspath = "expectedoutputs/TestContour/"
    AdagucTestTools().mkdir_p(testresultspath)

    @pytest.mark.parametrize(
        ("filetocheck", "styles", "width", "height", "crs", "bbox", "tail"),
        [
            pytest.param(
                "test_contour_air_temperature_hagl.png",
                "temperature_contour",
                575,
                668,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                "FORMAT=image/png&TRANSPARENT=FALSE",
                id="plain",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_2x.png",
                "temperature_contour",
                1150,
                1336,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                "FORMAT=image/png&TRANSPARENT=FALSE",
                # Another pixel density for the contour tracer
                id="2x",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_2x_shaded_extrasmooth.png",
                "temperature_shaded_extrasmooth",
                1150,
                1336,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                # True colour: shading, contours and legend need more than 256 colours. In a palette image, the colour
                # quantization amplifies small rendering differences into colour changes over the whole image.
                "FORMAT=image/png32&TRANSPARENT=FALSE&SHOWLEGEND=TRUE",
                # Classed shading with SmoothingFilter 6 and contour lines
                id="2x_shaded_extrasmooth",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_smoothed.png",
                "temperature_contour_smooth",
                1150,
                1336,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                "FORMAT=image/png&TRANSPARENT=FALSE",
                # SmoothingFilter removes the many small loops from grid-scale noise
                id="smoothed",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_dashed.png",
                "temperature_contour_dashed",
                1150,
                1336,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                "FORMAT=image/png&TRANSPARENT=TRUE",
                # Two dashed ContourLine definitions, like the pressure_cwk style
                id="dashed",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_dashed_opaque.png",
                "temperature_contour_dashed",
                1150,
                1336,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                "FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF",
                id="dashed_opaque",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_dashed_zoomed_mercator.png",
                "temperature_contour_dashed",
                686,
                1057,
                "EPSG:3857",
                "849140.1753254525,7851535.092767621,888288.2674508916,7911855.112267022",
                "FORMAT=image/png&TRANSPARENT=TRUE",
                # Zoomed in on a sharp turn of a contour line, in EPSG:3857
                id="dashed_zoomed_mercator",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_dashed_zoomed_mercator_opaque.png",
                "temperature_contour_dashed",
                686,
                1057,
                "EPSG:3857",
                "849140.1753254525,7851535.092767621,888288.2674508916,7911855.112267022",
                "FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF",
                id="dashed_zoomed_mercator_opaque",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_shaded.png",
                "temperature_shaded",
                575,
                668,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                # True colour: shading, contours and legend need more than 256 colours. In a palette image, the colour
                # quantization amplifies small rendering differences into colour changes over the whole image.
                "FORMAT=image/png32&TRANSPARENT=FALSE&SHOWLEGEND=TRUE",
                # ShadeInterval classes, no contour lines
                id="shaded",
            ),
            pytest.param(
                "test_contour_air_temperature_hagl_shaded_contour.png",
                "temperature_shaded_contour",
                575,
                668,
                "EPSG:32661",
                "-3384546.659457,1075289.936021,-713528.390451,3374842.088145",
                # True colour: shading, contours and legend need more than 256 colours. In a palette image, the colour
                # quantization amplifies small rendering differences into colour changes over the whole image.
                "FORMAT=image/png32&TRANSPARENT=FALSE&SHOWLEGEND=TRUE",
                # ShadeInterval classes with SmoothingFilter 4 and contour lines
                id="shaded_contour",
            ),
        ],
    )
    def test_contour_air_temperature_hagl(self, filetocheck: str, styles: str, width: int, height: int, crs: str, bbox: str, tail: str):
        """
        Contour lines drawn over a real, high resolution UWCW HA43 (DINI) air temperature field,
        to check that contour tracing (CImageOperators/drawContour.cpp) does not leave gaps on
        realistic data, across several styles, resolutions and projections. See the per-case
        comment above each pytest.param for what that specific case additionally exercises.
        """
        env = make_adaguc_env("adaguc.tests.contourtest.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        run_adaguc_and_compare_image(
            env,
            filetocheck,
            "DATASET=adaguc.tests.contourtest&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap"
            f"&LAYERS=air_temperature_hagl_contourtest&STYLES={styles}"
            f"&WIDTH={width}&HEIGHT={height}&CRS={crs}"
            f"&BBOX={bbox}"
            f"&{tail}",
            tolerance="antialiasing",  # contour labels and legend text
        )

    def test_contour_of_data_without_fillvalue(self):
        """
        A variable without a _FillValue attribute has no nodata value: every value is data, also 0. The nodata value was
        not set to anything then, and contour drawing compared with it: when it happened to be 0, the cells with value 0
        counted as cells without data, and no contour line was drawn. That gave an empty image for some requests and the
        contour lines for others. The data of this file is 0, with text written in it in other values.

        The request is sent several times: each one must give the same image.
        """
        env = make_adaguc_env("adaguc.tests.cacheheader.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        query = (
            "DATASET=adaguc.tests.cacheheader&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap&LAYERS=data&STYLES=testdata%2Fgeneric"
            "&WIDTH=360&HEIGHT=180&CRS=EPSG%3A4326&BBOX=-90,-180,90,180&FORMAT=image/png&TRANSPARENT=TRUE"
            "&time=2017-01-01T00:25:00Z&DIM_member=member3&elevation=5000"
        )
        run_adaguc_and_compare_image(env, "test_contour_of_data_without_fillvalue.png", query, tolerance="antialiasing")
        _, first, _ = AdagucTestTools().runADAGUCServer(query, env=env)
        for _ in range(8):
            status, data, _ = AdagucTestTools().runADAGUCServer(query, env=env)
            assert status == 0
            assert data == first

    @pytest.mark.parametrize(
        ("layer", "style"),
        [
            ("pressure", "pressure_contour"),
            ("pressure_packed", "pressure_contour"),
            ("pressure", "pressure_contour_smooth"),
        ],
    )
    def test_contour_of_a_flat_field_at_a_contour_level(self, layer: str, style: str):
        """
        Air pressure at a model level high in the atmosphere is the same over a large area: here exactly 237.0 hPa, which
        is a contour level of a style with a line every hPa. Such an area has no contour lines. Between four cells with
        the same value, the interpolated value was that value with a rounding error, a little above it for one pixel and
        a little below it for the next: that gave small dashes and loops of the 237 hPa line all over the area.

        In the south east the pressure goes down to 233 hPa, with the lines of 236, 235 and 234 hPa. See
        data/datasets/contour_plateau.
        """
        env = make_adaguc_env("adaguc.tests.contourplateau.xml", self.testresultspath, self.expectedoutputsspath)
        update_db(env)
        run_adaguc_and_compare_image(
            env,
            f"test_contour_of_a_flat_field_at_a_contour_level_{layer}_{style}.png",
            "DATASET=adaguc.tests.contourplateau&SERVICE=WMS&VERSION=1.3.0&REQUEST=GetMap"
            f"&LAYERS={layer}&STYLES={style}&WIDTH=740&HEIGHT=700&CRS=EPSG%3A3857"
            "&BBOX=-6500000,6800000,900000,13800000&FORMAT=image/png&TRANSPARENT=FALSE&BGCOLOR=0xFFFFFF",
            tolerance="antialiasing",
        )
