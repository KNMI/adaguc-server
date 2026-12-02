/******************************************************************************
 *
 * Project:  ADAGUC Server
 * Purpose:  Lists the datasets and the files that can be served with dataset= and source=
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-01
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

#include "CHandleAutoWMS.h"
#include "CDebugger.h"
#include "CServerError.h"
#include "CTString.h"
#include "json.hpp"
#include "utils/S3Lister.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <set>

const char *AUTOWMS_DATASETS_ROOT = "adaguc::datasets";

static const char *ZARR_STORE_EXTENSION = ".zarr";

static bool isVisibleDataset(const CServerConfig::XMLE_Dataset &dataset) { return dataset.attr.enabled == "true" && !dataset.attr.location.empty() && dataset.attr.hidden != "true"; }

static std::string stripSlashes(std::string path) {
  while (CT::startsWith(path, "/")) path.erase(0, 1);
  while (CT::endsWith(path, "/")) path.pop_back();
  return path;
}

/* The name of a <Dir> without name attribute: the last part of its basedir, for S3 that of its prefix or else the bucket */
static std::string getDefaultDirName(const CServerConfig::XMLE_Dir &dir) {
  std::string location = dir.attr.basedir;
  S3Directory s3Directory;
  if (parseS3Directory(location, s3Directory)) {
    location = s3Directory.bucket + "/" + s3Directory.prefix;
  }
  location = stripSlashes(location);
  return location.substr(location.find_last_of('/') + 1);
}

std::vector<AutoWMSRoot> getAutoWMSRoots(CServerParams *srvParam) {
  std::vector<AutoWMSRoot> roots;
  const auto *cfg = srvParam->cfg;
  const auto findRoot = [&roots](const std::string &name) { return std::ranges::find_if(roots, [&name](const auto &root) { return root.name == name; }); };

  // Datasets with the same name, or without name, are listed together
  for (const auto &dataset: cfg->Dataset) {
    if (!isVisibleDataset(dataset)) continue;
    std::string name = cleanRelativePath(dataset.attr.name);
    if (name.empty()) name = AUTOWMS_DATASETS_ROOT;
    auto root = findRoot(name);
    if (root == roots.end()) {
      roots.push_back({.name = name});
      root = roots.end() - 1;
    }
    root->datasets.push_back(&dataset);
  }
  if (cfg->AutoResource.empty() || !srvParam->isAutoResourceEnabled()) {
    return roots;
  }
  for (const auto &dir: cfg->AutoResource[0].Dir) {
    if (dir.attr.hidden == "true") continue;
    // A directory on disk can only be read when it has both a basedir and a prefix
    if (dir.attr.basedir.empty() || (!isS3Directory(dir.attr.basedir) && dir.attr.prefix.empty())) continue;
    std::string name = cleanRelativePath(dir.attr.name.empty() ? getDefaultDirName(dir) : dir.attr.name);
    if (name.empty()) name = "dir";
    std::string uniqueName = name;
    for (int number = 2; findRoot(uniqueName) != roots.end(); number++) {
      uniqueName = name + "-" + std::to_string(number);
    }
    roots.push_back({.name = uniqueName, .dir = &dir});
  }
  return roots;
}

const AutoWMSRoot *findAutoWMSRoot(const std::vector<AutoWMSRoot> &roots, const std::string &path) {
  const AutoWMSRoot *found = nullptr;
  for (const auto &root: roots) {
    if (path != root.name && !CT::startsWith(path, root.name + "/")) continue;
    if (found == nullptr || root.name.size() > found->name.size()) found = &root;
  }
  return found;
}

std::vector<std::string> getAutoWMSFolders(const std::vector<AutoWMSRoot> &roots, const std::string &path) {
  std::vector<std::string> folders;
  const std::string prefix = path.empty() ? "" : path + "/";
  for (const auto &root: roots) {
    if (!CT::startsWith(root.name, prefix) || root.name.size() == prefix.size()) continue;
    const std::string folder = root.name.substr(prefix.size(), root.name.find('/', prefix.size()) - prefix.size());
    if (std::ranges::find(folders, folder) == folders.end()) folders.push_back(folder);
  }
  return folders;
}

bool isAutoWMSFileName(const std::string &name) {
  static const std::vector<std::string> extensions = {".nc", ".nc4", ".hdf5", ".h5", ".png", ".json", ".geojson", ".csv"};
  const std::string lowerCaseName = CT::toLowerCase(name);
  return std::ranges::any_of(extensions, [&lowerCaseName](const auto &extension) { return CT::endsWith(lowerCaseName, extension); });
}

std::string encodeAutoWMSValue(const std::string &value) {
  static const char *hexDigits = "0123456789ABCDEF";
  std::string encoded;
  for (const unsigned char c: value) {
    if (isalnum(c) || c == '_' || c == '.' || c == '-' || c == '~') {
      encoded += (char)c;
    } else if (c == ' ') {
      encoded += '+';
    } else {
      encoded += '%';
      encoded += hexDigits[c >> 4];
      encoded += hexDigits[c & 15];
    }
  }
  return encoded;
}

std::string autoWMSEntriesToJSON(std::vector<AutoWMSEntry> entries, bool sort) {
  if (sort) {
    std::ranges::stable_sort(entries, [](const AutoWMSEntry &a, const AutoWMSEntry &b) {
      if (a.leaf != b.leaf) return b.leaf;
      return CT::toUpperCase(a.name) < CT::toUpperCase(b.name);
    });
  }
  auto result = nlohmann::ordered_json::array();
  for (const auto &entry: entries) {
    nlohmann::ordered_json item;
    item["path"] = entry.path;
    if (entry.leaf) item["adaguc"] = entry.adaguc;
    item["name"] = entry.name;
    item["leaf"] = entry.leaf;
    result.push_back(item);
  }
  nlohmann::ordered_json document;
  document["result"] = result;
  // A file name on disk does not have to be UTF-8
  return document.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

/* The URL of the server, to which KVP's can be added */
static std::string getServiceUrl(CServerParams *srvParam) {
  std::string url = srvParam->getOnlineResource();
  if (url.find('?') == std::string::npos) {
    url += "?";
  } else if (!CT::endsWith(url, "?") && !CT::endsWith(url, "&")) {
    url += "&";
  }
  return url;
}

/* The path is not repeated in the message: an error goes to the client as it is */
static int notFound() {
  CDBError("AutoWMS: path is not found");
  setExceptionType(ServiceExceptionType::InvalidDataset);
  return 1;
}

/* The names of the .xml files in a directory with datasets, on disk or on S3 */
static std::vector<std::string> listDatasetFiles(const std::string &location) {
  std::vector<std::string> fileNames;
  if (isS3Directory(location)) {
    try {
      fileNames = listS3Directory(location).files;
    } catch (int e) {
      // Why is in the log. The client does not get the address of the bucket: an error goes to the client as it is.
      resetErrors();
      CDBWarning("AutoWMS: unable to list the datasets in [%s]", location.c_str());
    }
  } else {
    std::error_code error;
    // Advanced with an error code: a directory that cannot be read further ends the listing, it does not throw
    for (std::filesystem::directory_iterator files(location, error), end; !error && files != end; files.increment(error)) {
      std::error_code fileError;
      if (files->is_regular_file(fileError)) fileNames.push_back(files->path().filename().string());
    }
    if (error) {
      CDBWarning("AutoWMS: unable to list the datasets in [%s]: %s", location.c_str(), error.message().c_str());
    }
  }
  // A dataset is served from <name>.xml, in lower case
  std::erase_if(fileNames, [](const auto &fileName) { return !CT::endsWith(fileName, ".xml"); });
  return fileNames;
}

static void listDatasets(const AutoWMSRoot &root, const std::string &serviceUrl, std::vector<AutoWMSEntry> &entries) {
  // A dataset that is in several directories is read from the first one
  std::set<std::string> names;
  for (const auto *dataset: root.datasets) {
    for (const auto &fileName: listDatasetFiles(dataset->attr.location)) {
      const std::string name = fileName.substr(0, fileName.size() - 4);
      if (!names.insert(name).second) continue;
      // The datasets of a Dataset in a folder are named with the folder in front
      const std::string folder = getDatasetFolder(*dataset);
      const std::string datasetName = folder.empty() ? name : folder + "/" + name;
      entries.push_back({.path = "/" + root.name + "/" + fileName, .name = name, .adaguc = serviceUrl + "dataset=" + encodeAutoWMSValue(datasetName) + "&", .leaf = true});
    }
  }
}

/* Lists a directory of Zarr stores on S3. subPath is relative to the Dir, without slashes at its start and end. */
static int listDirectoryOnS3(const CServerConfig::XMLE_Dir &dir, const std::string &subPath, const AutoWMSRoot &root, const std::string &serviceUrl, std::vector<AutoWMSEntry> &entries) {
  S3DirectoryListing listing;
  try {
    listing = listS3Directory(dir.attr.basedir, subPath);
  } catch (int e) {
    // Why is in the log. The client does not get the address of the bucket: an error goes to the client as it is.
    resetErrors();
    CDBError("AutoWMS: unable to list Dir [%s]", root.name.c_str());
    return 1;
  }
  const std::string subPathPrefix = subPath.empty() ? "" : subPath + "/";
  const std::string pathPrefix = "/" + root.name + "/" + subPathPrefix;
  // The stores of a Dir with a name are given with that name in front, see CServerParams::checkResolvePath
  const std::string dirName = cleanRelativePath(dir.attr.name);
  const std::string sourcePrefix = (dirName.empty() ? "" : dirName + "/") + subPathPrefix;
  for (const auto &name: listing.directories) {
    entries.push_back({.path = pathPrefix + name, .name = name});
  }
  for (const auto &name: listing.stores) {
    entries.push_back({.path = pathPrefix + name, .name = name, .adaguc = serviceUrl + "source=" + encodeAutoWMSValue(sourcePrefix + name) + "&", .leaf = true});
  }
  return 0;
}

/* Lists a directory on disk. subPath is relative to the Dir, without slashes at its start and end. */
static int listDirectoryOnDisk(const CServerConfig::XMLE_Dir &dir, const std::string &subPath, const AutoWMSRoot &root, const std::string &serviceUrl, std::vector<AutoWMSEntry> &entries) {
  char baseDirectory[PATH_MAX], directory[PATH_MAX];
  if (realpath(dir.attr.basedir.c_str(), baseDirectory) == nullptr) {
    CDBError("AutoWMS: the basedir of Dir [%s] is not a directory", root.name.c_str());
    return 1;
  }
  // The same path that source= is resolved with, see CServerParams::checkResolvePath
  if (realpath((dir.attr.prefix + "/" + subPath).c_str(), directory) == nullptr) {
    return notFound();
  }
  // The server cannot leave the basedir, also not through a symbolic link
  if (!isRealPathInDirectory(directory, baseDirectory)) {
    CDBError("AutoWMS: path is outside the basedir of Dir [%s]", root.name.c_str());
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  }
  std::error_code error;
  std::filesystem::directory_iterator files(directory, error);
  if (error) {
    return notFound();
  }
  const std::string pathPrefix = "/" + root.name + "/" + (subPath.empty() ? "" : subPath + "/");
  // Advanced with an error code: a directory that cannot be read further ends the listing, it does not throw
  for (const std::filesystem::directory_iterator end; !error && files != end; files.increment(error)) {
    const auto &file = *files;
    std::error_code fileError;
    const std::string name = file.path().filename().string();
    const bool isDirectory = file.is_directory(fileError);
    // Hidden directories are not shown
    if (isDirectory && CT::startsWith(name, ".")) continue;
    // A Zarr store is a directory, but it is opened as one file
    const bool isZarrStore = isDirectory && CT::endsWith(CT::toLowerCase(name), ZARR_STORE_EXTENSION);
    if (isZarrStore || (file.is_regular_file(fileError) && isAutoWMSFileName(name))) {
      const std::string source = (subPath.empty() ? "" : subPath + "/") + name;
      entries.push_back({.path = pathPrefix + name, .name = name, .adaguc = serviceUrl + "source=" + encodeAutoWMSValue(source) + "&", .leaf = true});
    } else if (isDirectory) {
      entries.push_back({.path = pathPrefix + name, .name = name});
    }
  }
  return 0;
}

int CHandleAutoWMS::process(CServerParams *srvParam, const std::string &request) {
  if (request != "GETFILES") {
    CDBError("AutoWMS: only REQUEST=GETFILES is supported");
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  }
  if (!srvParam->autoWMSPathIsSet) {
    CDBError("AutoWMS: mandatory parameter PATH is missing");
    setExceptionType(ServiceExceptionType::UnprocessableEntity);
    return 1;
  }

  // The path is /<name of a named directory>[/<path below it>], or that of a folder that leads to named directories
  const std::string path = cleanRelativePath(srvParam->autoWMSPath);
  // The top level lists every bucket of a S3BucketList, a path in a bucket needs only that bucket
  if (path.empty()) {
    srvParam->addAllS3BucketsOfLists();
  } else {
    srvParam->addS3BucketOfList(path.substr(0, path.find('/')));
  }
  const auto roots = getAutoWMSRoots(srvParam);
  const AutoWMSRoot *root = findAutoWMSRoot(roots, path);
  const auto folders = getAutoWMSFolders(roots, path);
  if (root == nullptr && folders.empty() && !path.empty()) {
    return notFound();
  }

  std::vector<AutoWMSEntry> entries;
  for (const auto &folder: folders) {
    entries.push_back({.path = "/" + (path.empty() ? "" : path + "/") + folder, .name = folder});
  }
  if (root != nullptr) {
    const std::string subPath = path.size() > root->name.size() ? path.substr(root->name.size() + 1) : "";
    // The same tokens that source= allows: what is listed can be opened. This refuses .. too.
    if (!checkIfPathHasValidTokens(subPath)) {
      CDBError("AutoWMS: invalid token(s) in the path");
      setExceptionType(ServiceExceptionType::UnprocessableEntity);
      return 1;
    }
    // Hidden directories are not listed, and are not listed by asking for them either
    if (std::ranges::any_of(CT::split(subPath, "/"), [](const auto &part) { return CT::startsWith(part, "."); })) {
      return notFound();
    }
    int status = 0;
    if (root->dir == nullptr) {
      listDatasets(*root, getServiceUrl(srvParam), entries);
    } else if (isS3Directory(root->dir->attr.basedir)) {
      status = listDirectoryOnS3(*root->dir, subPath, *root, getServiceUrl(srvParam), entries);
    } else {
      status = listDirectoryOnDisk(*root->dir, subPath, *root, getServiceUrl(srvParam), entries);
    }
    if (status != 0) return status;
  }

  // Folders that only lead to named directories stay in the order of the configuration
  const std::string json = autoWMSEntriesToJSON(entries, root != nullptr);
  printf("%s%c%c\n", "Content-Type:application/json", 13, 10);
  printf("%s", json.c_str());
  return 0;
}
