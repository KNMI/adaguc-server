#include "./ConfigurationUtils.h"
#include "S3Lister.h"
#include "CCDFZarrIO.h"
#include <CAutoResource.h>
#include "Definitions.h"
#include "parseQueryString.h"
#include <ranges>
#include <algorithm>
#include <vector>
#include "CTString.h"
#include "CStopWatch.h"

std::vector<std::string> getEnabledDatasetsConfigurations(CServerParams *srvParam) {
  std::vector<std::string> datasetList;
  // All datasets: those of every bucket of a S3BucketList too
  srvParam->addAllS3BucketsOfLists();
  if (srvParam->cfg->Dataset.size() == 0) {
    CDBWarning("No dataset paths are configured");
  }
  for (const auto &dataset: srvParam->cfg->Dataset) {
    if (dataset.attr.enabled == ("true") && dataset.attr.location.empty() == false) {
      if (srvParam->verbose) {
        CDBDebug("Checking dataset location %s", dataset.attr.location.c_str());
      }
      std::vector<std::string> files;
      if (isS3Directory(dataset.attr.location)) {
        // In a directory on S3: only the file names are given, CAutoResource::configureDataset finds the dataset by its name
        try {
          for (const auto &file: listS3Directory(dataset.attr.location).files) {
            if (CT::endsWith(file, ".xml")) files.push_back(file);
          }
        } catch (int e) {
          CDBWarning("Unable to list the datasets in [%s]", dataset.attr.location.c_str());
        }
      } else {
        files = CDirReader::listDir(dataset.attr.location.c_str(), false, "^.*\\.xml$");
      }
      if (files.size() == 0) {
        CDBWarning("No datasets found in directory [%s]", dataset.attr.location.c_str());
      }
      // In the same order every time, also on disk
      std::sort(files.begin(), files.end());
      // The datasets of a Dataset in a folder are named with the folder in front, see getDatasetFolder
      const std::string folder = getDatasetFolder(dataset);
      if (!folder.empty()) {
        for (auto &file: files) file = folder + "/" + CT::basename(file);
      }
      datasetList.insert(datasetList.end(), files.begin(), files.end());
    }
  }
  return datasetList;
}

// TODO: configure a list of possible extensions for adaguc at a central place
bool checkIfPathIsFile(std::string filePath) {
  // A directory of Zarr stores on S3 is a https URL too, but it is listed like a directory
  if (isS3Directory(filePath)) {
    return false;
  }
  // A Zarr store is a directory, but it is read as one file
  if (CDFZarrReader::isZarrLocation(filePath)) {
    return true;
  }
  return (CT::endsWith(filePath, ".nc") || CT::endsWith(filePath, ".h5") || CT::endsWith(filePath, ".hdf5") || CT::endsWith(filePath, ".he5") || CT::endsWith(filePath, ".png") ||
          CT::endsWith(filePath, ".csv") || CT::endsWith(filePath, ".geojson") || CT::endsWith(filePath, ".json") || CT::startsWith(filePath, "http://") || CT::startsWith(filePath, "https://") ||
          CT::startsWith(filePath, "dodsc://"));
}

void serverLogFunctionNothing(const char *) {}

/* Set config file from environment variable ADAGUC_CONFIG */
int setCRequestConfigFromEnvironment(CRequest *request, std::string additionalDataset) {
  char *configfile = getenv("ADAGUC_CONFIG");
  if (configfile != NULL) {
    std::string configWithAdditionalDataset = configfile;
    if (additionalDataset.empty() == false) {
      configWithAdditionalDataset += ",";
      configWithAdditionalDataset += additionalDataset;
    }

    StopWatch_Measure("Start parseAndCheckConfigFile");
    int status = parseAndCheckConfigFile(configWithAdditionalDataset, request->getServerParams());

    /* Check logging level */
    if (request->getServerParams()->isDebugLoggingEnabled() == false) {
      setDebugFunction(serverLogFunctionNothing);
    }
    StopWatch_Measure("Done parseAndCheckConfigFile");
    return status;
  } else {
    CDBError("No configuration file is set. Please set ADAGUC_CONFIG environment variable accordingly.");
    return 1;
  }
  return 0;
}

int parseAndCheckConfigFile(std::string configFile, CServerParams *srvParam) {
  if (configFile.empty()) {
    CDBError("No config file set");
    return 1;
  }
  // The configfile can be a comma separated list of configuration files
  std::vector<std::string> configFileList = CT::split(configFile, ",");

  StopWatch_Measure("Start first parseConfigFile %s", configFile.c_str());

  // Parse the main configuration file
  int status = srvParam->parseConfigFile(configFileList[0]);
  if (status != 0 || srvParam->configObj.Configuration.size() != 1) {
    CDBError("Invalid XML file %s", configFile.c_str());
    return 1;
  }

  srvParam->configFileName = configFile;
  srvParam->cfg = &srvParam->configObj.Configuration[0];

  // The buckets of the main configuration become Dataset and Dir elements, before a dataset is looked for. Those of a
  // S3BucketList are read when they are asked for.
  srvParam->addS3Buckets();

  StopWatch_Measure("Start next parseConfigFile");
  // Include additional config files given as argument
  if (configFileList.size() > 1) {
    for (size_t j = 1; j < configFileList.size() - 1; j++) {
      if (srvParam->verbose) {
        CDBDebug("Include '%s'", configFileList[j].c_str());
      }

      status = srvParam->parseConfigFile(configFileList[j]);
      StopWatch_Measure("!done  %s", configFileList[j].c_str());
      if (status != 0) {
        CDBError("There is an error with include '%s'", configFileList[j].c_str());
        return 1;
      }
    }

    // The last configration file is considered the dataset one, strip path and extension and give it to configurer
    const std::string &datasetConfigFile = configFileList[configFileList.size() - 1];
    srvParam->datasetLocation = CT::basename(datasetConfigFile);
    srvParam->datasetLocation = CT::substring(srvParam->datasetLocation, 0, CT::lastIndexOf(srvParam->datasetLocation, "."));
    // A dataset in a folder keeps its folder: mybucket/radar.xml is the dataset mybucket/radar
    srvParam->addS3BucketOfDataset(datasetConfigFile);
    std::string datasetFolder, datasetFileName;
    if (splitDatasetFolder(srvParam->cfg, datasetConfigFile, datasetFolder, datasetFileName)) {
      srvParam->datasetLocation = datasetFolder + "/" + srvParam->datasetLocation;
    }
    if (srvParam->verbose) {
      CDBDebug("Dataset name based on passed configfile is [%s]", srvParam->datasetLocation.c_str());
    }

    StopWatch_Measure("start configureDataset");

    status = CAutoResource::configureDataset(srvParam, false);
    StopWatch_Measure("done configureDataset");
    if (status != 0) {
      CDBError("ConfigureDataset failed for %s", configFileList[1].c_str());
      return status;
    }
  }

  // Check if a dataset was given in the querystring
  if (getDatasetFromQueryString(*srvParam) != 0) {
    return 1;
  }
  // Include additional config files given in the include statement of the config file, last config file is included first
  for (const auto &include: std::views::reverse(srvParam->cfg->Include)) {
    if (include.attr.location.empty() == false) {
      if (srvParam->verbose) {
        CDBDebug("Include '%s'", include.attr.location.c_str());
      }

      StopWatch_Measure("Start parseConfigFile  %s", include.attr.location.c_str());
      status = srvParam->parseConfigFile(include.attr.location);
      StopWatch_Measure("Done parseConfigFile %s", include.attr.location.c_str());
      if (status != 0) {
        CDBError("There is an error with include '%s'", include.attr.location.c_str());
        return 1;
      }
    }
  }

  // Check for mandatory attributes in Layer
  int layerIndex = -1;
  for (const auto &layer: srvParam->cfg->Layer) {
    layerIndex++;
    if (layer.attr.type == ("database")) {
      if (layer.Variable.size() == 0) {
        CDBError("Configuration error at layer %d: <Variable> not defined", layerIndex);
        return 1;
      }
      if (layer.FilePath.size() == 0) {
        CDBError("Configuration error at layer %d: <FilePath> not defined", layerIndex);
        return 1;
      }
    }
  }

  return status;
}
