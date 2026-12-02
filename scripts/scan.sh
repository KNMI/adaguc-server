#!/bin/bash

THISSCRIPTDIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" >/dev/null 2>&1 && pwd )"
. ${THISSCRIPTDIR}/adaguc-server-chkconfig.sh

ADAGUC_DATASET=''
VERBOSE='--verboseoff'
RESCAN=''
RECREATETABLES=''
NOCLEAN=''
TIMEOUTOKILL="4m"
ADAGUC_AUTOREMOVENONMATCHINGFILES='FALSE'

NC='\033[0m'       # Text Reset
RED='\033[0;31m'          # Red
GREEN='\033[0;32m'        # Green
BLUE='\033[0;34m'         # Blue
EXECCOLOR=$BLUE

SCAN_EXITCODE_FILENOMATCH=64  #  File is available but does not match any of the available datasets
SCAN_EXITCODE_DATASETNOEXIST=65  # The reason for this status code is that the dataset configuration file does not exist.
SCAN_EXITCODE_SCANERROR=66  #  An error occured during scanning
SCAN_EXITCODE_FILENOEXIST=67  # The file does not exist on the file system
SCAN_EXITCODE_FILENOMATCH_ISDELETED=68  #  File does not match any of the available datasets and is deleted
SCAN_EXITCODE_TIMEOUT=124  # The process timed out


translateerrorcode () {
  case $STATUSCODE in
  ${SCAN_EXITCODE_FILENOMATCH}) echo "No matching datasets" ;;
  ${SCAN_EXITCODE_FILENOMATCH_ISDELETED}) echo "No matching datasets, file is deleted from fs." ;;
  ${SCAN_EXITCODE_DATASETNOEXIST}) echo "Config not found" ;;
  ${SCAN_EXITCODE_SCANERROR}) echo "Scan error" ;;
  ${SCAN_EXITCODE_FILENOEXIST}) echo "File not found" ;;
  1) echo "Generic scan error" ;;
  ${SCAN_EXITCODE_TIMEOUT}) echo "Command timed out" ;;
  *) ;;
  esac
}


usage () {
    echo "This script uses adaguc-server to scan files and datasets. It ingests indexing information into the database"
    echo "  [-f] <file to add> [-d] <datasetname>             [Scan a single file for specified dataset]"
    echo "  [-f] <file to add>                                [Scan a single file, dataset is automatically detected]"
    echo "  [-f] <file to add> [-x] (or -xf)                  [Scan a single file, dataset is automatically detected, file is removed if not associated with any dataset]"
    echo "  [-d] <datasetname>                                [Scan a dataset, all layers within dataset will be checked]"
    echo "  [-d] \"*\"                                          [Scan all available datasets]"
    echo "  [-c] <datasetname>                                [Check / lint a dataset for issues]"
    echo "  [-l]                                              [List all datasets]"
    echo "  [-v]                                              [Verbose logging]"
    echo "  [-r]                                              [Rescan by ignoring file modification date of files (--rescan)]"
    echo "  [-t]                                              [Drops and recreates database tables for matching file or dataset (--recreate)]"
    echo "  [-k]                                              [Keep index information in database, disable cleaning (--noclean)]"
    echo "  [-m]                                              [Update dataset and layermetadata table only (--updatelayermetadata)]"
    echo "  [-e]                                              [Inspect environment]"
    exit
}

runscancommand () {
  local command=$@
  echo "[scancommand] ${command}"
  printf "${EXECCOLOR}"
  $command
  OUT=$?
  printf $NC
  return $OUT
}

runscancommandwithtimeout () {
  local command=$@
  echo "[scancommand] ${command}"
  printf "${EXECCOLOR}"
  timeout $TIMEOUTOKILL $command
  OUT=$?
  printf $NC
  return $OUT
}
while getopts "d:c:f:vtkrlmexh" o; do
    case "${o}" in
        d)
            ADAGUC_DATASET=${OPTARG}
            ;;
        c)
            ADAGUC_DATASET_LINT=True
            ADAGUC_DATASET=${OPTARG}
            ;;
        f)
            ADAGUC_DATAFILE=${OPTARG}
            ;;
        v)
            VERBOSE=''
            ;;
        r)
            RESCAN='--rescan'
            ;;
        t)
            RECREATETABLES='--recreate'
            ;;
        k)
            NOCLEAN='--noclean'
            ;;
        m)
            echo "Updating layermetadata table"
            command="${ADAGUC_PATH}/bin/adagucserver --updatelayermetadata --config ${ADAGUC_CONFIG}"
            runscancommand ${command}
            OUT=$?
            exit ${OUT}
            ;;
        l)
            # The datasets of all Dataset elements of the configuration, on disk and in buckets
            ${ADAGUC_PATH}/bin/adagucserver --listdatasets --config ${ADAGUC_CONFIG}
            ;;
        e)
            env | grep "ADAGUC"
            ;;
        x)
            ADAGUC_AUTOREMOVENONMATCHINGFILES='TRUE'
            ;;
        h)
            usage
            ;;
        *)
            usage
            ;;
    esac
done


if [ $OPTIND -eq 1 ]; then usage; fi

ADAGUC_COMMAND="--updatedb"

# Lint a dataset
if [ "${ADAGUC_DATASET_LINT}" == "True" ]; then
  ADAGUC_COMMAND="--lint"
fi

### Scan a file for a specified dataset ###    case "${o}" in

if [[ -n "${ADAGUC_DATASET}" &&  -n "${ADAGUC_DATAFILE}" ]]; then
  STATUSCODE=0
  echo "[SCAN] Adding file [${ADAGUC_DATAFILE}] to dataset [${ADAGUC_DATASET}]:"
  command="${ADAGUC_PATH}/bin/adagucserver ${ADAGUC_COMMAND} ${NOCLEAN} ${VERBOSE} ${RESCAN} ${RECREATETABLES} --config ${ADAGUC_CONFIG},${ADAGUC_DATASET} --path ${ADAGUC_DATAFILE}"
  runscancommandwithtimeout ${command}
  OUT=$?
  if [ ${OUT} -ne 0 ]; then
    STATUSCODE=${OUT}
    printf "${RED}[SCAN] [WARN] Code ${STATUSCODE}: $(translateerrorcode ${STATUSCODE}). Command was: [${command}].${NC}\n"
  fi
  exit ${STATUSCODE}
fi

### Scan a file ###
if [[ -n "${ADAGUC_DATAFILE}" ]]; then

  basediroffile=${ADAGUC_DATAFILE%/*}
  basenameoffile="${ADAGUC_DATAFILE##*/}"
  
  STATUSCODE=0
  echo "[SCAN] Adding file [${ADAGUC_DATAFILE}] to dataset [${alldatasets}]:"
  command="${ADAGUC_PATH}/bin/adagucserver ${ADAGUC_COMMAND} --autofinddataset ${NOCLEAN} ${VERBOSE} ${RESCAN} ${RECREATETABLES} --config ${ADAGUC_CONFIG} --path ${ADAGUC_DATAFILE}"
  runscancommandwithtimeout ${command}
  OUT=$?
  if [ ${OUT} -ne 0 ]; then
    STATUSCODE=${OUT}
    printf "${RED}[SCAN] [WARN] Code ${STATUSCODE}: $(translateerrorcode ${STATUSCODE}). Command was: [${command}]${NC}\n"
  fi
  # Non matching files should be removed to avoid cluttering the fs with unrecognized files
  if [ ${STATUSCODE} -eq ${SCAN_EXITCODE_FILENOMATCH} ]; then
    if [ "$ADAGUC_AUTOREMOVENONMATCHINGFILES" = "TRUE" ]; then
      printf "${RED}[SCAN] [WARN] !!! File is not associated to any dataset configuration and ADAGUC_AUTOREMOVENONMATCHINGFILES=TRUE: Now deleting file [${ADAGUC_DATAFILE}].${NC}\n"
      rm -f ${ADAGUC_DATAFILE}
      exit ${SCAN_EXITCODE_FILENOMATCH_ISDELETED}
    fi
  fi
  exit ${STATUSCODE} 
fi

# Scan a dataset
if [[ -n "${ADAGUC_DATASET}" ]] && [ "${ADAGUC_DATASET}" != "*" ]; then
  STATUSCODE=0
  printf "[SCAN] Scanning dataset [${ADAGUC_DATASET}]:\n"
  command="${ADAGUC_PATH}/bin/adagucserver ${ADAGUC_COMMAND} ${NOCLEAN} ${VERBOSE} ${RESCAN} ${RECREATETABLES} --config ${ADAGUC_CONFIG},${ADAGUC_DATASET}"
  runscancommand ${command}
  OUT=$?
  if [ ${OUT} -ne 0 ]; then
    STATUSCODE=${OUT}
    printf "${RED}[SCAN] [WARN] Code ${STATUSCODE}: $(translateerrorcode ${STATUSCODE}). Command was: [${command}]${NC}\n"
  fi
  exit ${STATUSCODE} 
fi

# Scan all datasets
if [[ -n "${ADAGUC_DATASET}" ]] && [ "${ADAGUC_DATASET}" == "*" ]; then
  echo "[SCAN] Scanning all datasets"
  STATUSCODE=0
  # The datasets of all Dataset elements of the configuration, on disk and in buckets
  for configfile in $(${ADAGUC_PATH}/bin/adagucserver --listdatasets --config ${ADAGUC_CONFIG}) ;do
    printf "\n[SCAN] Scanning full dataset [${configfile}]:\n"
    command="${ADAGUC_PATH}/bin/adagucserver ${ADAGUC_COMMAND} ${NOCLEAN} ${VERBOSE} ${RESCAN} ${RECREATETABLES} --config ${ADAGUC_CONFIG},${configfile}"
    runscancommand ${command}
    OUT=$?
    if [ ${OUT} -ne 0 ]; then
      STATUSCODE=${OUT}
      printf "${RED}[SCAN] [WARN] Code ${STATUSCODE}: $(translateerrorcode ${STATUSCODE}).${NC}\n"
    fi
  done
  if [ ${STATUSCODE} -ne 0 ]; then
   printf "${RED}[SCAN] [WARN] Code ${STATUSCODE}: $(translateerrorcode ${STATUSCODE}).${NC}\n"
  fi
  exit ${STATUSCODE} 
fi

