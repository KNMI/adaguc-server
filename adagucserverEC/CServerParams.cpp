/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  ADAGUC OGC Server
 * Author:   Maarten Plieger, plieger "at" knmi.nl, GST - GeoSpatialTeam KNMI
 * Date:     2026-09-10
 *
 ******************************************************************************
 *
 * Copyright 2026, Royal Netherlands Meteorological Institute (KNMI)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ******************************************************************************/
#include <algorithm>
#include <cstdio>
#include "CReadFile.h"
#include "CServerParams.h"
#include "CDebugger.h"
#include "CTString.h"
#include "CDirReader.h"
#include "CStopWatch.h"
#include <traceTimings/traceTimings.h>
#include <cstring>
#include "utils/StyleSheetValidation.h"
#include "utils/StyleSheetHandler.h"
#include "utils/lintDataset.h"
#include "utils/S3Lister.h"
#include "CServerError.h"

CWMSExtensions::CWMSExtensions() {
  opacity = 100;
  colorScaleRangeSet = false;
  numColorBands = -1;
  numColorBandsSet = false;
  logScale = false;
}

char debugLoggingIsEnabled = -1; // Not configured yet, 1 means enabled, 0 means disabled

bool CServerParams::isDebugLoggingEnabled() const {
  if (debugLoggingIsEnabled == 0)
    return false;
  else if (debugLoggingIsEnabled == 1)
    return true;
  else if (cfg && cfg->Logging.size() > 0) {
    if (cfg->Logging[cfg->Logging.size() - 1].attr.debug == ("false")) {
      debugLoggingIsEnabled = 0;
      return false;
    }
  }
  debugLoggingIsEnabled = 1;
  return true;
}

bool CServerParams::isAutoLocalFileResourceEnabled() {
  /* When a dataset is configured, autoscan should be disabled */
  if (this->datasetLocation.empty() == false) {
    return false;
  }
  if (autoLocalFileResourceEnabled == -1) {
    autoLocalFileResourceEnabled = 0;
    if (cfg->AutoResource.size() > 0) {
      if (cfg->AutoResource[0].attr.enablelocalfile == ("true")) autoLocalFileResourceEnabled = 1;
    }
  }
  if (autoLocalFileResourceEnabled == 1) return true;
  return false;
}

bool CServerParams::isAutoResourceEnabled() { return isAutoLocalFileResourceEnabled(); }

bool checkIfPathHasValidTokens(const std::string &path) { return checkForValidTokens(path, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/_-+:. ,[]"); }

std::string cleanRelativePath(const std::string &path) {
  std::string cleanPath;
  for (const auto &part: CT::split(path, "/")) {
    if (part.empty()) continue;
    cleanPath += (cleanPath.empty() ? "" : "/") + part;
  }
  return cleanPath;
}

std::string getDatasetFolder(const CServerConfig::XMLE_Dataset &dataset) {
  const std::string name = cleanRelativePath(dataset.attr.name);
  const auto slash = name.find_last_of('/');
  return slash == std::string::npos ? "" : name.substr(0, slash);
}

bool splitDatasetFolder(const CServerConfig::XMLE_Configuration *cfg, const std::string &datasetName, std::string &folder, std::string &nameInFolder) {
  folder = "";
  nameInFolder = datasetName;
  const auto slash = datasetName.find_last_of('/');
  if (cfg == nullptr || slash == std::string::npos || slash + 1 == datasetName.size()) return false;
  const std::string candidate = cleanRelativePath(datasetName.substr(0, slash));
  if (candidate.empty() || !std::ranges::any_of(cfg->Dataset, [&candidate](const auto &dataset) { return getDatasetFolder(dataset) == candidate; })) return false;
  folder = candidate;
  nameInFolder = datasetName.substr(slash + 1);
  return true;
}

bool isRealPathInDirectory(const std::string &realPath, const std::string &baseDirectory) {
  if (baseDirectory.empty()) return false;
  // /data/adaguc-data-other is not in /data/adaguc-data
  const std::string baseDirectoryWithSlash = CT::endsWith(baseDirectory, "/") ? baseDirectory : baseDirectory + "/";
  return realPath == baseDirectory || CT::startsWith(realPath, baseDirectoryWithSlash);
}

bool checkForValidTokens(const std::string &path, const std::string &validPATHTokens) {
  // Check for valid tokens
  size_t invalidPos = path.find_first_not_of(validPATHTokens);
  if (invalidPos != std::string::npos) {
    CDBDebug("Invalid token '%c' in '%s'", path[invalidPos], path.c_str());
    return false;
  }
  // Check for sequences
  if (path.find("..") != std::string::npos) {
    CDBDebug("Invalid sequence in '%s'", path.c_str());
    return false;
  }
  return true;
}

bool CServerParams::checkResolvePath(const std::string &path, std::string &outputtedResolvedPath) {
  if (cfg->AutoResource.size() > 0) {
    // A store in a bucket of a S3BucketList is <bucket>/adaguc::data/<path>: that bucket is read now
    const auto bucketEnd = path.find("/adaguc::data/");
    if (bucketEnd != std::string::npos) addS3BucketOfList(path.substr(0, bucketEnd));

    // Needs to be configured otherwise it will be denied.
    if (cfg->AutoResource[0].Dir.size() == 0) {
      CDBDebug("No Dir elements defined");
      return false;
    }

    if (checkIfPathHasValidTokens(path) == false) {
      CDBDebug("Invalid tokens in path");
      return false;
    }

    // The stores that the path can be in the S3 directories, these are looked at after the directories on disk
    std::vector<std::string> s3StoreLocations;

    for (size_t d = 0; d < cfg->AutoResource[0].Dir.size(); d++) {
      const auto &dir = cfg->AutoResource[0].Dir[d];
      const std::string &dirPrefix = dir.attr.prefix;

      if (isS3Directory(dir.attr.basedir)) {
        // A S3 directory with a name: its stores are given with that name in front, which tells directories apart that
        // have stores at the same path, like several buckets
        const std::string dirName = cleanRelativePath(dir.attr.name);
        if (!dirName.empty()) {
          const std::string storeLocation = CT::startsWith(path, dirName + "/") ? getS3StoreLocation(dir.attr.basedir, path.substr(dirName.size() + 1)) : "";
          if (!storeLocation.empty()) {
            outputtedResolvedPath = storeLocation;
            return true;
          }
          continue;
        }
        const std::string storeLocation = getS3StoreLocation(dir.attr.basedir, path);
        if (!storeLocation.empty()) s3StoreLocations.push_back(storeLocation);
        continue;
      }

      char baseDir[PATH_MAX];
      if (realpath(dir.attr.basedir.c_str(), baseDir) == NULL) {
        CDBError("Skipping AutoResource[0]->Dir[%lu]->basedir: Configured value is not a valid realpath", d);
        continue;
      }

      if (strlen(baseDir) > 0 && !dirPrefix.empty()) {
        // Prepend the prefix to make the absolute path
        std::string pathToCheck = dirPrefix + "/" + path;
        // Make a realpath
        char szResolvedPath[PATH_MAX];
        // Inside the basedir: /data/adaguc-data-other is not inside /data/adaguc-data
        if (realpath(pathToCheck.c_str(), szResolvedPath) != NULL && isRealPathInDirectory(szResolvedPath, baseDir)) {
          outputtedResolvedPath = szResolvedPath;
          return true;
        }
      } else {
        if (strlen(baseDir) == 0) {
          CDBDebug("basedir not defined");
        }
        if (dirPrefix.empty()) {
          CDBDebug("prefix not defined");
        }
      }
    }

    // The S3 directories without a name. With one of them the store is not looked up first: the reader reports it when it
    // is not there. With more of them it is the first directory that has the store.
    for (const auto &storeLocation: s3StoreLocations) {
      if (s3StoreLocations.size() == 1 || isS3StoreComplete(storeLocation)) {
        outputtedResolvedPath = storeLocation;
        return true;
      }
    }
  } else {
    CDBDebug("No AutoResource enabled");
  }
  return false;
}

void CServerParams::setOnlineResource(const std::string &r) { _onlineResource = r; };

const std::string &CServerParams::getOnlineResource() {
  if (_onlineResource.length() > 0) {
    return _onlineResource;
  }
  if (cfg->OnlineResource.size() == 0) {
    // No Online resource is given.
    const char *pszADAGUCOnlineResource = getenv("ADAGUC_ONLINERESOURCE");
    _onlineResource = pszADAGUCOnlineResource == NULL ? "" : pszADAGUCOnlineResource;
    return _onlineResource;
  }

  const std::string &onlineResource = cfg->OnlineResource[0].attr.value;

  // A full path is given in the configuration
  if (CT::startsWith(onlineResource, "http")) {
    _onlineResource = onlineResource;
    return _onlineResource;
  }

  // Only the last part is given, we need to prepend the HTTP_HOST environment variable.
  const char *pszHTTPHost = getenv("HTTP_HOST");
  if (pszHTTPHost == NULL) {
    CDBError("Unable to determine HTTP_HOST");
    _onlineResource = "";
    return _onlineResource;
  }
  _onlineResource = std::string("http://") + pszHTTPHost + onlineResource;
  return _onlineResource;
}

bool CServerParams::checkBBOXXYOrder(const char *projName) {
  if (OGCVersion == WMS_VERSION_1_3_0) {
    std::string_view projNameString = projName == NULL ? std::string_view(geoParams.crs) : std::string_view(projName);
    auto comp = [projNameString](const CServerConfig::XMLE_Projection &a) { return a.attr.id == projNameString; };
    auto it = std::find_if(cfg->Projection.begin(), cfg->Projection.end(), comp);
    if (it != cfg->Projection.end()) {
      return CT::equalsIgnoreCase((*it).attr.invertxyforwms130, "true");
    }
  }
  return false;
}

/**
 * Returns a stringlist with all possible legends available for this Legend config object.
 * This is usually a configured legend element in a layer, or a configured legend element in a style.
 * @param Legend a XMLE_Legend object configured in a style or in a layer
 * @return Pointer to a new stringlist with all possible legend names, must be deleted with delete. Is NULL on failure.
 */
std::vector<std::string> getLegendNames(const std::vector<CServerConfig::XMLE_Legend> &Legend) {
  if (Legend.size() == 0) {
    return {"rainbow"};
  }
  std::vector<std::string> stringList;
  for (size_t j = 0; j < Legend.size(); j++) {
    std::vector<std::string> l1 = CT::split(Legend[j].elementValue, ",");
    std::erase_if(l1, [](const std::string &s) { return s.empty(); });
    stringList.insert(stringList.end(), l1.begin(), l1.end());
  }
  return stringList;
}

int dataRestriction = -1;
int checkDataRestriction() {
  if (dataRestriction != -1) return dataRestriction;

  // By default no restrictions
  int dr = ALLOW_WCS | ALLOW_GFI | ALLOW_METADATA;
  const char *data = getenv("ADAGUC_DATARESTRICTION");
  if (data != NULL) {
    dr = ALLOW_NONE;
    std::string temp(data);
    temp = CT::toUpperCase(temp);
    if (temp == ("TRUE")) {
      dr = ALLOW_NONE;
    }
    if (temp == ("FALSE")) {
      dr = ALLOW_WCS | ALLOW_GFI | ALLOW_METADATA;
    }
    // Decompose into stringlist and check each item
    std::vector<std::string> items = CT::split(temp, "|");
    for (size_t j = 0; j < items.size(); j++) {
      CT::replaceSelf(items[j], "\"", "");
      if (items[j] == ("ALLOW_GFI")) dr |= ALLOW_GFI;
      if (items[j] == ("ALLOW_WCS")) dr |= ALLOW_WCS;
      if (items[j] == ("ALLOW_METADATA")) dr |= ALLOW_METADATA;
      if (items[j] == ("SHOW_QUERYINFO")) dr |= SHOW_QUERYINFO;
    }
  }

  dataRestriction = dr;
  return dataRestriction;
}

const std::string timeFormatAllowedCharsString = "0123456789:TZ-/. _ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz()*";
// Checks if time is an iso time format
// 2024-05-25T08:00:00Z or 2024-05-25T08:00:00, '*' is also allowed.
bool checkTimeFormat(const std::string &timeToCheck) {
  if (timeToCheck == "*") return true;
  if (timeToCheck.length() < 18 || timeToCheck.at(10) != 'T') return false;
  return timeToCheck.find_first_not_of(timeFormatAllowedCharsString) == std::string::npos;
}

// Substitutes the standard ADAGUC_* environment variables in the configuration data
static void substituteStandardEnvironment(std::string &configFileData) {
  /* Substitute ADAGUC_PATH */
  const char *pszADAGUC_PATH = getenv("ADAGUC_PATH");
  if (pszADAGUC_PATH != NULL) {
    std::string adagucPath = makeCleanPath(pszADAGUC_PATH) + "/";
    CT::replaceSelf(configFileData, "{ADAGUC_PATH}", adagucPath);
  }

  /* Substitute ADAGUC_TMP */
  const char *pszADAGUC_TMP = getenv("ADAGUC_TMP");
  CT::replaceSelf(configFileData, "{ADAGUC_TMP}", pszADAGUC_TMP == NULL ? "/tmp/" : pszADAGUC_TMP);

  /* Substitute the others only when set */
  for (const char *name: {"ADAGUC_DB", "ADAGUC_DATASET_DIR", "ADAGUC_DATA_DIR", "ADAGUC_AUTOWMS_DIR"}) {
    const char *value = getenv(name);
    if (value != NULL) CT::replaceSelf(configFileData, std::string("{") + name + "}", value);
  }
}

// Substitutes the variables declared by <Environment> elements, using the environment value or the default
static void substituteExtraEnvironment(std::string &configFileData, const std::vector<CServerConfig::XMLE_Environment> &environments, bool verbose) {
  for (const auto &env: environments) {
    const std::string &name = env.attr.name;
    const std::string &defaultVal = env.attr.defaultVal;
    if (name.empty() || defaultVal.empty()) {
      CDBWarning("Environment element found, but either name or default are not set [%s] [%s]", name.c_str(), defaultVal.c_str());
      continue;
    }
    if (!CT::startsWith(name, CSERVERPARAMS_ADAGUCENV_PREFIX)) {
      CDBWarning("Environment element found, but it is not prefixed with [%s]", CSERVERPARAMS_ADAGUCENV_PREFIX);
      continue;
    }
    const char *environmentValue = getenv(name.c_str());
    const char *value = environmentValue != NULL ? environmentValue : defaultVal.c_str();
    std::string substituteName = "{" + name + "}";
    if (verbose) {
      CDBDebug("Replacing %s with %s value %s", substituteName.c_str(), environmentValue != NULL ? "environment" : "default", value);
    }
    CT::replaceSelf(configFileData, substituteName, value);
  }
}

int CServerParams::parseConfigFile(const std::string &pszConfigFile) {
  StopWatch_Measure("CServerParams::parseConfigFile start %s", pszConfigFile.c_str());
  std::string configFileData;
  // A file on S3, like an include of a dataset that is in a bucket
  std::string s3Directory, s3FileName;
  if (parseS3FileLocation(pszConfigFile, s3Directory, s3FileName)) {
    if (readS3File(s3Directory, s3FileName, configFileData) != 200) {
      // Where it is on S3 is in the log: an error goes to the client as it is
      CDBError("Unable to read configuration file [%s] from S3", s3FileName.c_str());
      return 1;
    }
    if (parseConfigData(configFileData, s3FileName) == 0) {
      return 0;
    }
    CDBError("Invalid XML file %s", s3FileName.c_str());
    return 1;
  }
  try {
    configFileData = readFile(pszConfigFile);
  } catch (int e) {
    CDBError("Unable to open configuration file [%s], error %d", pszConfigFile.c_str(), e);
    return 1;
  }
  StopWatch_Measure("CServerParams::parseConfigFile: File contents read.");
  if (parseConfigData(configFileData, CT::basename(pszConfigFile)) == 0) {
    return 0;
  }
  CDBError("Invalid XML file %s", pszConfigFile.c_str());
  return 1;
}

int CServerParams::parseConfigData(std::string configFileData, const std::string &datasetName) {
  try {
    substituteStandardEnvironment(configFileData);

    StopWatch_Measure("CServerParams::parseConfigFile: substituteStandardEnvironment done");

    // Environment elements declare extra variables to substitute. Finding them requires parsing the XML first,
    // so this extra pass is only done when the file can contain them.
    if (configFileData.find("Environment") != std::string::npos) {
      StopWatch_Measure("CServerParams::parseConfigFile start extra substitutions");
      CServerConfig environmentConfig;
      if (parseConfig(&environmentConfig, configFileData, datasetName) == 0 && !environmentConfig.Configuration.empty()) {
        substituteExtraEnvironment(configFileData, environmentConfig.Configuration[0].Environment, verbose);
      }
    }
    StopWatch_Measure("CServerParams::parseConfigFile: substituteExtraEnvironment done");
  } catch (int e) {
    CDBError("Exception %d in substituting", e);
  }

  StopWatch_Measure("CServerParams::parseConfigFile start parseConfig");
  int status = parseConfig(&configObj, configFileData, datasetName);
  StopWatch_Measure("CServerParams::parseConfigFile done parseConfig");
  if (status == 0 && lintOutputEnabled) {
    numXMLAttributesNotRecognized += lintConfiguredStyles(configFileData, datasetName);
  }

  return status == 0 && configObj.Configuration.size() == 1 ? 0 : 1;
}

bool makeS3BucketDatasetAndDir(const CServerConfig::XMLE_S3Bucket &bucket, CServerConfig::XMLE_Dataset &dataset, bool &hasDataset, CServerConfig::XMLE_Dir &dir, bool &hasDir) {
  hasDataset = hasDir = false;
  const std::string name = cleanRelativePath(bucket.attr.name);
  // The location is the URL of the bucket, or of a path in it. A fragment is not needed; only its region is used.
  std::string url = CT::trim(bucket.attr.location);
  std::string region = bucket.attr.region;
  const auto hash = url.find('#');
  if (hash != std::string::npos) {
    for (const auto &parameter: CT::split(url.substr(hash + 1), "&")) {
      if (region.empty() && CT::startsWith(parameter, "aws.region=")) region = parameter.substr(11);
    }
    url = url.substr(0, hash);
  }
  while (CT::endsWith(url, "/")) url.pop_back();
  const std::string regionParameter = region.empty() ? "" : "&aws.region=" + region;
  if (name.empty() || !isS3Directory(url + "/#mode=s3")) {
    return false;
  }
  // The paths in the bucket, config and data when they are not given. An empty path leaves that part out.
  const std::string configPath = cleanRelativePath(bucket.attr.hasConfigPath ? bucket.attr.configpath : "config");
  const std::string dataPath = cleanRelativePath(bucket.attr.hasDataPath ? bucket.attr.datapath : "data");
  if (!configPath.empty()) {
    dataset.attr.name = name + "/adaguc::datasets";
    dataset.attr.enabled = "true";
    dataset.attr.hidden = bucket.attr.hidden;
    dataset.attr.location = url + "/" + configPath + "/#mode=s3" + regionParameter;
    hasDataset = true;
  }
  if (!dataPath.empty()) {
    dir.attr.name = name + "/adaguc::data";
    dir.attr.hidden = bucket.attr.hidden;
    dir.attr.basedir = url + "/" + dataPath + "/#mode=zarr,s3" + regionParameter;
    hasDir = true;
  }
  return true;
}

bool isS3BucketListName(const std::string &name) {
  static const std::string allowed = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-:.";
  return !name.empty() && name[0] != '.' && name.find_first_not_of(allowed) == std::string::npos;
}

void CServerParams::addS3Bucket(const CServerConfig::XMLE_S3Bucket &bucket, std::set<std::string> *takenFolders) {
  CServerConfig::XMLE_Dataset dataset;
  CServerConfig::XMLE_Dir dir;
  bool hasDataset, hasDir;
  if (!makeS3BucketDatasetAndDir(bucket, dataset, hasDataset, dir, hasDir)) {
    CDBWarning("S3Bucket [%s] is skipped: it needs a name and the http(s) URL of a bucket as location", bucket.attr.name.c_str());
    return;
  }
  const std::string name = cleanRelativePath(bucket.attr.name);
  const bool isTaken = takenFolders != nullptr ? takenFolders->contains(name) : std::ranges::any_of(cfg->Dataset, [&name](const auto &other) { return getDatasetFolder(other) == name; });
  if (isTaken) {
    CDBWarning("S3Bucket [%s] is skipped: there is already a bucket or Dataset with that name", name.c_str());
    return;
  }
  if (hasDataset) {
    cfg->Dataset.push_back(dataset);
    if (takenFolders != nullptr) takenFolders->insert(name);
  }
  // The stores of a bucket are served like files, when that is configured
  if (hasDir && !cfg->AutoResource.empty()) cfg->AutoResource[0].Dir.push_back(dir);
}

void CServerParams::addS3Buckets() {
  if (cfg == nullptr) return;
  // A copy: adding a bucket does not change what is gone over
  const std::vector<CServerConfig::XMLE_S3Bucket> buckets = cfg->S3Bucket;
  for (const auto &bucket: buckets) {
    addS3Bucket(bucket);
  }
}

bool CServerParams::addS3BucketFile(const std::string &file, const std::string &name, std::set<std::string> *takenFolders) {
  std::string fileData;
  try {
    fileData = readFile(file);
  } catch (int e) {
    return false;
  }
  substituteStandardEnvironment(fileData);
  CServerConfig bucketConfig;
  if (parseConfig(&bucketConfig, fileData, CT::basename(file)) != 0 || bucketConfig.Configuration.size() != 1) {
    // A file that cannot be read as a bucket is left out: its errors are not those of the request
    resetErrors();
    CDBWarning("Invalid bucket configuration [%s]", file.c_str());
    return true;
  }
  // Only its bucket is read, and that is named after the file
  const auto &buckets = bucketConfig.Configuration[0].S3Bucket;
  if (buckets.empty()) return true;
  if (buckets.size() > 1) {
    CDBWarning("Only the first S3Bucket of [%s] is used: a file has one bucket, named after the file", file.c_str());
  }
  CServerConfig::XMLE_S3Bucket bucket = buckets[0];
  if (!bucket.attr.name.empty() && bucket.attr.name != name) {
    CDBWarning("The name [%s] of the S3Bucket in [%s] is not used: the bucket is named [%s] after its file", bucket.attr.name.c_str(), file.c_str(), name.c_str());
  }
  bucket.attr.name = name;
  addS3Bucket(bucket, takenFolders);
  return true;
}

void CServerParams::addS3BucketOfList(const std::string &name) {
  if (cfg == nullptr || allS3BucketListsRead || cfg->S3BucketList.empty() || !isS3BucketListName(name)) return;
  // Each name is looked for once, also when there is no bucket with that name
  if (!s3BucketListNamesRead.insert(name).second) return;
  for (const auto &bucketList: cfg->S3BucketList) {
    if (bucketList.attr.location.empty()) continue;
    if (addS3BucketFile(bucketList.attr.location + "/" + name + ".xml", name)) return;
  }
}

void CServerParams::addS3BucketOfDataset(const std::string &datasetName) {
  const auto slash = datasetName.find_last_of('/');
  if (slash == std::string::npos) return;
  addS3BucketOfList(cleanRelativePath(datasetName.substr(0, slash)));
}

void CServerParams::addAllS3BucketsOfLists() {
  if (cfg == nullptr || allS3BucketListsRead) return;
  allS3BucketListsRead = true;
  if (cfg->S3BucketList.empty()) return;
  // The folders that are taken, to not go over all Dataset elements for each bucket
  std::set<std::string> takenFolders;
  for (const auto &dataset: cfg->Dataset) {
    takenFolders.insert(getDatasetFolder(dataset));
  }
  for (const auto &bucketList: cfg->S3BucketList) {
    if (bucketList.attr.location.empty()) continue;
    // A directory that is not there has no buckets
    std::vector<std::string> files;
    try {
      files = CDirReader::listDir(bucketList.attr.location.c_str(), false, "^.*\\.xml$");
    } catch (...) {
    }
    std::sort(files.begin(), files.end());
    for (const auto &file: files) {
      const std::string fileName = CT::basename(file);
      const std::string name = fileName.substr(0, fileName.size() - 4);
      if (!isS3BucketListName(name)) {
        CDBWarning("The bucket configuration [%s] is skipped: the name of a bucket has only letters, digits and _ - : .", file.c_str());
        continue;
      }
      // A bucket that a request asked for is there already, and the first directory with a name has the bucket
      if (!s3BucketListNamesRead.insert(name).second) continue;
      addS3BucketFile(file, name, &takenFolders);
    }
  }
}

// Returns the real path of a directory with a trailing slash, or empty when it does not exist
static std::string realDirectory(const std::string &path) {
  char *resolved = realpath(path.c_str(), nullptr);
  if (resolved == nullptr) return "";
  std::string directory = std::string(resolved) + "/";
  free(resolved);
  return directory;
}

// Resolves a png file from a STYLESHEET (SymbolInterval file, LegendGraphic value) to its real path. Only existing .png files in the
// symbol directories (or below) are allowed: {ADAGUC_PATH}data/symbols, {ADAGUC_PATH}data/resources and {ADAGUC_DATASET_DIR}.
// The error is the same for every refusal, so it does not tell whether a file exists.
static bool resolveStyleSheetPngFile(std::string &file) {
  std::vector<std::string> symbolDirs;
  if (const char *adagucPath = getenv("ADAGUC_PATH")) {
    symbolDirs.push_back(realDirectory(std::string(adagucPath) + "/data/symbols"));
    symbolDirs.push_back(realDirectory(std::string(adagucPath) + "/data/resources"));
  }
  if (const char *datasetDir = getenv("ADAGUC_DATASET_DIR")) {
    symbolDirs.push_back(realDirectory(datasetDir));
  }
  std::string path = file;
  substituteStandardEnvironment(path);
  char *resolved = realpath(path.c_str(), nullptr);
  std::string resolvedPath = resolved == nullptr ? "" : resolved;
  free(resolved);
  bool inSymbolDir = std::any_of(symbolDirs.begin(), symbolDirs.end(), [&](const std::string &dir) { return !dir.empty() && resolvedPath.starts_with(dir); });
  if (!inSymbolDir || !resolvedPath.ends_with(".png")) {
    CDBError("STYLESHEET: file [%s] is not a .png in a symbol directory", file.c_str());
    return false;
  }
  file = resolvedPath;
  return true;
}

int CServerParams::applyStyleSheet(const std::string &styleSheetXml) {
  if (cfg == nullptr) return 1;
  // XML starts with '<'. Anything else is read as base64 encoded XML, optionally compressed.
  std::optional<std::string> decoded = styleSheetToXml(styleSheetXml);
  if (!decoded) return 1;
  std::string xml = std::move(*decoded);
  if (xml.starts_with("<?xml")) {
    size_t declarationEnd = xml.find("?>");
    xml = declarationEnd == std::string::npos ? "" : CT::trim(std::string_view(xml).substr(declarationEnd + 2));
  }
  if (!xml.starts_with("<Configuration")) {
    xml = "<Configuration>" + xml + "</Configuration>";
  }
  if (!isAllowedStyleSheet(xml)) return 1;

  CServerConfig styleSheetConfig;
  if (parseConfig(&styleSheetConfig, xml, "STYLESHEET") != 0 || styleSheetConfig.Configuration.size() != 1) {
    CDBError("Unable to parse STYLESHEET");
    return 1;
  }
  auto &received = styleSheetConfig.Configuration[0];
  if (received.Style.size() > 1) {
    CDBError("STYLESHEET may contain at most one Style, got %zu", received.Style.size());
    return 1;
  }
  for (auto &style: received.Style) {
    // Every IncludeStyle adds the elements of the included style again
    if (style.IncludeStyle.size() > 4) {
      CDBError("STYLESHEET may contain at most 4 IncludeStyle elements, got %zu", style.IncludeStyle.size());
      return 1;
    }
    // drawContour has one bit per contour line
    if (style.ContourLine.size() > 32) {
      CDBError("STYLESHEET may contain at most 32 ContourLine elements, got %zu", style.ContourLine.size());
      return 1;
    }
    // Every DataPostProc goes over the whole grid, and add_dataobject allocates a grid
    if (style.DataPostProc.size() > 8) {
      CDBError("STYLESHEET may contain at most 8 DataPostProc elements, got %zu", style.DataPostProc.size());
      return 1;
    }
    // Other algorithms use name for a layer or file
    for (const auto &dataPostProc: style.DataPostProc) {
      if (!dataPostProc.attr.name.empty() && dataPostProc.attr.algorithm != "add_dataobject") {
        CDBError("STYLESHEET: DataPostProc attribute [name] is only allowed for add_dataobject");
        return 1;
      }
    }
    for (auto &symbolInterval: style.SymbolInterval) {
      if (!resolveStyleSheetPngFile(symbolInterval.attr.file)) return 1;
    }
    // The LegendGraphic value is read as an image by CCreateLegend
    for (auto &legendGraphic: style.LegendGraphic) {
      if (!legendGraphic.attr.value.empty() && !resolveStyleSheetPngFile(legendGraphic.attr.value)) return 1;
    }
    // Only configured styles may be included. Checked before the STYLESHEET style is appended, so it cannot include
    // itself: including itself several times would multiply at every level of nesting.
    for (const auto &includeStyle: style.IncludeStyle) {
      if (getServerStyleIndexByName(includeStyle.attr.name) < 0) {
        CDBError("STYLESHEET: IncludeStyle [%s] is not a configured style", includeStyle.attr.name.c_str());
        return 1;
      }
    }
  }

  // Replace in place, so indices into cfg->Legend stay valid
  for (const auto &receivedLegend: received.Legend) {
    auto it = std::find_if(cfg->Legend.begin(), cfg->Legend.end(), [&receivedLegend](const auto &legend) { return legend.attr.name == receivedLegend.attr.name; });
    if (it != cfg->Legend.end()) {
      *it = receivedLegend;
    } else {
      cfg->Legend.push_back(receivedLegend);
    }
  }
  // A Legend of the STYLESHEET style must be configured or in the STYLESHEET
  for (const auto &style: received.Style) {
    for (const auto &legend: style.Legend) {
      if (!legend.elementValue.empty() && getServerLegendIndexByName(legend.elementValue) < 0) {
        CDBError("STYLESHEET: Legend [%s] is not configured or in the STYLESHEET", legend.elementValue.c_str());
        return 1;
      }
    }
  }
  // Appended, not looked up by name: CDataSource::getStyle uses it for every layer
  if (received.Style.size() == 1) {
    cfg->Style.push_back(received.Style[0]);
    styleSheetStyleIndex = cfg->Style.size() - 1;
  }
  return 0;
}

std::string CServerParams::getResponseHeaders(int mode) {
  auto tracingHeaders = traceTimingsGetHeader();
  if (cfg != nullptr && cfg->Settings.size() > 0) {
    std::string cacheString = "\r\nCache-Control:max-age=";
    if (mode == CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE) {
      if (!cfg->Settings[0].attr.cache_age_volatileresources.empty()) {
        if (atoi(cfg->Settings[0].attr.cache_age_volatileresources.c_str()) != 0) {
          cacheString += std::to_string(atoi(cfg->Settings[0].attr.cache_age_volatileresources.c_str()));
          return cacheString + tracingHeaders;
        }
      }
    } else if (mode == CSERVERPARAMS_CACHE_CONTROL_OPTION_FULLYCACHEABLE) {
      if (!cfg->Settings[0].attr.cache_age_cacheableresources.empty()) {
        if (atoi(cfg->Settings[0].attr.cache_age_cacheableresources.c_str()) != 0) {
          cacheString += std::to_string(atoi(cfg->Settings[0].attr.cache_age_cacheableresources.c_str()));
          return cacheString + tracingHeaders;
        }
      }
    }
  }
  return tracingHeaders;
}

std::tuple<float, std::string> CServerParams::getContourFont() {
  float contourFontSize = 8;
  std::string legendfontLocation;
  for (size_t wmsNr = 0; wmsNr < this->cfg->WMS.size(); wmsNr += 1) {
    for (size_t fontNr = 0; fontNr < this->cfg->WMS[wmsNr].ContourFont.size(); fontNr += 1) {
      if (!this->cfg->WMS[wmsNr].ContourFont[fontNr].attr.size.empty()) {
        contourFontSize = atof(this->cfg->WMS[wmsNr].ContourFont[fontNr].attr.size.c_str());
      }
      if (!this->cfg->WMS[wmsNr].ContourFont[fontNr].attr.location.empty()) {
        legendfontLocation = this->cfg->WMS[wmsNr].ContourFont[fontNr].attr.location;
      }
    }
  }

  return std::make_tuple(contourFontSize, legendfontLocation);
}

std::tuple<float, std::string> CServerParams::getLegendFont() {
  float legendFontSize;
  std::string legendfontLocation;
  std::tie(legendFontSize, legendfontLocation) = this->getContourFont();

  for (size_t wmsNr = 0; wmsNr < this->cfg->WMS.size(); wmsNr += 1) {
    for (size_t fontNr = 0; fontNr < this->cfg->WMS[wmsNr].LegendFont.size(); fontNr += 1) {
      if (!this->cfg->WMS[wmsNr].LegendFont[fontNr].attr.size.empty()) {
        legendFontSize = atof(this->cfg->WMS[wmsNr].LegendFont[fontNr].attr.size.c_str());
      }
      if (!this->cfg->WMS[wmsNr].LegendFont[fontNr].attr.location.empty()) {
        legendfontLocation = this->cfg->WMS[wmsNr].LegendFont[fontNr].attr.location;
      }
    }
  }

  return std::make_tuple(legendFontSize, legendfontLocation);
}

bool CServerParams::useMetadataTable() {
  size_t numSettings = this->cfg->Settings.size();
  if (numSettings > 0) {
    const auto &settings = this->cfg->Settings[numSettings - 1];
    if (CT::equalsIgnoreCase(settings.attr.enablemetadatacache, "false")) {
      return false;
    }
  }
  return true;
}

bool CServerParams::isEdrEnabled() {
  size_t numSettings = this->cfg->Settings.size();
  if (numSettings > 0) {
    const auto &settings = this->cfg->Settings[numSettings - 1];
    return CT::equalsIgnoreCase(settings.attr.enable_edr, "true");
  }
  return true;
}

int CServerParams::getServerLegendIndexByName(const std::string &legendName) {
  auto comp = [&legendName](const CServerConfig::XMLE_Legend &a) { return a.attr.name == legendName; };
  auto it = std::find_if(cfg->Legend.begin(), cfg->Legend.end(), comp);
  return it == cfg->Legend.end() ? -1 : it - cfg->Legend.begin();
}

int CServerParams::getServerStyleIndexByName(const std::string &styleName) {
  if (styleName.empty()) {
    CDBError("No style name provided");
    return -1;
  }
  if (styleName == ("default")) {
    return -1;
  }
  // Remove last slash (/). E.g. windbarbs/shaded => windbarbs
  std::string_view sanitizedStyleName = std::string_view(styleName).substr(0, styleName.find('/'));

  auto comp = [sanitizedStyleName](const CServerConfig::XMLE_Style &a) { return a.attr.name == sanitizedStyleName; };
  auto it = std::find_if(cfg->Style.begin(), cfg->Style.end(), comp);
  int index = it == cfg->Style.end() ? -1 : it - cfg->Style.begin();

  return index;
}
