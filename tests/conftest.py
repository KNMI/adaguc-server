import filecmp
from os import environ, getenv
from pathlib import Path
import subprocess
import sys
import resource


import numpy as np
import pytest
from netCDF4 import Dataset


def determine_db_host():
    test_env = getenv("TEST_IN_CONTAINER", "").strip()

    if test_env == "github_build":
        return "localhost"
    elif test_env == "local_build":
        return "host.docker.internal"
    else:
        return "localhost"


DB_HOST = determine_db_host()
ADAGUC_DB = f"user=adaguc password=adaguc host={DB_HOST} dbname=adaguc_test port=54321"


def set_env_vars():
    if "ADAGUC_CONFIG" in environ:
        environ.pop("ADAGUC_CONFIG")
    if "QUERY_STRING" in environ:
        environ.pop("QUERY_STRING")

    ADAGUC_PATH = Path(__file__).parent.parent.as_posix() + "/"
    environ["ADAGUC_PATH"] = ADAGUC_PATH
    environ["ADAGUC_DATASET_DIR"] = f"{ADAGUC_PATH}/data/config/datasets/"
    environ["ADAGUC_DATA_DIR"] = f"{ADAGUC_PATH}/data/datasets/"
    environ["ADAGUC_AUTOWMS_DIR"] = f"{ADAGUC_PATH}/data/datasets/"
    environ["ADAGUC_DB"] = ADAGUC_DB
    environ["ADAGUC_ENABLELOGBUFFER"] = "FALSE"
    environ["ADAGUC_TRACE_TIMINGS"] = "FALSE"
    environ["ADAGUC_TMP"] = f"{ADAGUC_PATH}/tests/tmp/"
    environ["ADAGUC_FONT"] = f"{ADAGUC_PATH}/data/fonts/FreeSans.ttf"
    environ["ADAGUC_ONLINERESOURCE"] = ""
    environ["ADAGUC_LOGFILE"] = f"{ADAGUC_PATH}/tests/log/adaguc-server.log"
    Path(environ["ADAGUC_LOGFILE"]).parent.mkdir(parents=True, exist_ok=True)


def ensure_adaguc_test_db():
    # We can only drop/recreate adaguc_test when connected to a different dbname
    maintenance_db = f"user=adaguc password=adaguc host={DB_HOST} dbname=postgres port=54321"

    # Verify testing db is running
    try:
        subprocess.run(["psql", maintenance_db, "-c", "SELECT 1"], check=True)
    except subprocess.CalledProcessError:
        print("No Adaguc test database available. Please run:\n")
        print("\tdocker compose -f Docker/docker-compose-test.yml up -Vd")
        sys.exit(1)

    # Clear testing db and create initial database
    sql = """
        DROP DATABASE IF EXISTS adaguc_test;
        CREATE DATABASE adaguc_test;
    """
    subprocess.run(["psql", maintenance_db], input=sql, text=True, check=True)


set_env_vars()
ensure_adaguc_test_db()

# Set coredump size to unlimited, equivalent of `ulimit -c unlimited`
resource.setrlimit(resource.RLIMIT_CORE, (resource.RLIM_INFINITY, resource.RLIM_INFINITY))


DATASETS_LOADED = set()


def clean_temp_dir():
    """
    Cleans the temporary folder
    """
    from adaguc.AdagucTestTools import AdagucTestTools

    AdagucTestTools().cleanTempDir()


POLAR_GRID_LON_0 = -30


def write_polar_stereographic_longitude_grid(path: str):
    """
    Writes a north polar stereographic grid of 100 x 100 cells of 60 km, with the pole in the middle. Every cell holds
    its own longitude, from 0 to 360 degrees. With lon_0 at 30 degrees west the dateline crosses the rows of the grid
    at an angle, through two cells next to each other in most rows.
    """
    edges = np.linspace(-3.0e6, 3.0e6, 101)
    centres = (edges[:-1] + edges[1:]) / 2
    x, y = np.meshgrid(centres, centres)
    with Dataset(path, "w") as dataset:
        dataset.createDimension("x", len(centres))
        dataset.createDimension("y", len(centres))
        dataset.createDimension("time", 1)
        for name in ("x", "y"):
            axis = dataset.createVariable(name, "f8", (name,))
            axis.standard_name = f"projection_{name}_coordinate"
            axis.units = "m"
            axis[:] = centres
        time = dataset.createVariable("time", "f8", ("time",))
        time.standard_name = "time"
        time.units = "seconds since 2020-01-01 00:00:00"
        time[:] = [0]
        projection = dataset.createVariable("projection", "i4")
        projection.grid_mapping_name = "polar_stereographic"
        projection.proj4_params = f"+proj=stere +lat_0=90 +lon_0={POLAR_GRID_LON_0} +lat_ts=60 +a=6378137 +b=6356752 +units=m +no_defs"
        longitude = dataset.createVariable("longitude", "f4", ("time", "y", "x"))
        longitude.grid_mapping = "projection"
        longitude.units = "degrees"
        # In a north polar stereographic projection the longitude is the angle around the pole, from the meridian lon_0
        longitude[0] = np.mod(POLAR_GRID_LON_0 + np.degrees(np.arctan2(x, -y)), 360)


def make_adaguc_autoresource_env(testresultspath_actual: str = "", testresultspath_expected: str = "") -> dict:
    """
    Return a dictionary with ADAGUC_CONFIG as key, and the value set to a default dataset + a given dataset.
    Format is ready to pass into update_db() and runADAGUCServer().
    """
    clean_temp_dir()
    ADAGUC_PATH = environ["ADAGUC_PATH"]
    config = f"{ADAGUC_PATH}/data/config/adaguc.autoresource.xml"
    return {"ADAGUC_CONFIG": config, "ADAGUC_TESTPATH_ACTUAL": testresultspath_actual, "ADAGUC_TESTPATH_EXPECTED": testresultspath_expected}


def make_adaguc_env(dataset: str = "", testresultspath_actual: str = "", testresultspath_expected: str = "") -> dict:
    """
    Return a dictionary with ADAGUC_CONFIG as key, and the value set to a default dataset + a given dataset.
    Format is ready to pass into update_db() and runADAGUCServer().
    """
    clean_temp_dir()
    ADAGUC_PATH = environ["ADAGUC_PATH"]

    config = f"{ADAGUC_PATH}/data/config/adaguc.tests.dataset.xml"

    if dataset:
        if not dataset.endswith(".xml"):
            dataset = dataset + ".xml"
        config = f"{config},{dataset}"

    return {"ADAGUC_CONFIG": config, "ADAGUC_TESTPATH_ACTUAL": testresultspath_actual, "ADAGUC_TESTPATH_EXPECTED": testresultspath_expected}


def reset_datasetsloaded():
    DATASETS_LOADED.clear()


def clean_postgres():
    """Clears the test database and invalidates cached dataset scans."""
    from adaguc.AdagucTestTools import AdagucTestTools

    reset_datasetsloaded()
    AdagucTestTools().cleanPostgres()


def update_db(adaguc_env: dict, *, filepath: str | None = None, force_update: bool = False):
    """
    Run `--updatedb` if it has not been run before for the given environment. When executed multiple times
    with the same environment, no additional `--updatedb` calls will be made, unless `force_update` is enabled.

    - `adaguc_env`: Environment configuration with `ADAGUC_CONFIG` as key.
    - `filepath`: Keyword only. Only update this file or directory (`--path`), instead of everything in the dataset.
    - `force_update`: Keyword only. Always execute `--updatedb`, even if it has run before.
    """

    adaguc_config = adaguc_env.get("ADAGUC_CONFIG")

    if not force_update and adaguc_config in DATASETS_LOADED:
        return

    from adaguc.AdagucTestTools import AdagucTestTools

    args = ["--updatedb"]
    if adaguc_env:
        args += ["--config", adaguc_config]
    if filepath:
        args += ["--path", filepath]

    status, *_ = AdagucTestTools().runADAGUCServer(args=args, env=adaguc_env, isCGI=False)
    assert status == 0
    if not force_update:
        DATASETS_LOADED.add(adaguc_config)


def run_adaguc_and_compare_image(env, filename, query_string, tolerance="exact"):
    """
    Compares a image for a given query_string to a filename in the expected testresult folder.
    """
    from adaguc.AdagucTestTools import AdagucTestTools

    status, data, headers = AdagucTestTools().runADAGUCServer(
        query_string,
        env=env,
    )
    assert status == 0

    AdagucTestTools().writetofile(env["ADAGUC_TESTPATH_ACTUAL"] + filename, data)
    assert AdagucTestTools().compareImage(
        env["ADAGUC_TESTPATH_EXPECTED"] + filename,
        env["ADAGUC_TESTPATH_ACTUAL"] + filename,
        tolerance=tolerance,
    )


def run_adaguc_and_compare_getcapabilities(env, filename, query_string):
    """
    Compares a XML GetCapabilities for a given query_string to a filename in the expected testresult folder.
    """
    from adaguc.AdagucTestTools import AdagucTestTools

    status, data, headers = AdagucTestTools().runADAGUCServer(
        query_string,
        env=env,
    )
    assert status == 0

    AdagucTestTools().writetofile(env["ADAGUC_TESTPATH_ACTUAL"] + filename, data)
    assert AdagucTestTools().compareGetCapabilitiesXML(env["ADAGUC_TESTPATH_ACTUAL"] + filename, env["ADAGUC_TESTPATH_EXPECTED"] + filename)


def run_adaguc_and_compare_file(env, filename, query_string):
    """
    Compares a file for a given query_string to a filename in the expected testresult folder.
    """
    from adaguc.AdagucTestTools import AdagucTestTools

    status, data, headers = AdagucTestTools().runADAGUCServer(
        query_string,
        env=env,
    )
    assert status == 0

    AdagucTestTools().writetofile(env["ADAGUC_TESTPATH_ACTUAL"] + filename, data)
    file_is_equal = filecmp.cmp(env["ADAGUC_TESTPATH_ACTUAL"] + filename, env["ADAGUC_TESTPATH_EXPECTED"] + filename, shallow=False)
    assert file_is_equal


def run_adaguc_and_compare_json(env, filename, query_string, expected_status_code=0):
    """
    Compares a json for a given query_string to a filename in the expected testresult folder.
    """
    from adaguc.AdagucTestTools import AdagucTestTools

    status, data, headers = AdagucTestTools().runADAGUCServer(
        query_string,
        env=env,
    )
    assert status == expected_status_code
    AdagucTestTools().writetofile(env["ADAGUC_TESTPATH_ACTUAL"] + filename, data)
    assert AdagucTestTools().compareJson(env["ADAGUC_TESTPATH_ACTUAL"] + filename, env["ADAGUC_TESTPATH_EXPECTED"] + filename)
