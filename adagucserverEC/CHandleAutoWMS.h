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

#ifndef CHANDLEAUTOWMS_H
#define CHANDLEAUTOWMS_H

#include "CServerParams.h"
#include <string>
#include <vector>

/**
 * SERVICE=AUTOWMS&REQUEST=GETFILES&PATH=<path> lists what the server can serve, to browse it like a file system:
 *
 *   PATH=                          The top level directories: adaguc::datasets and one for each <Dir> of <AutoResource>
 *   PATH=/adaguc::datasets         The datasets, each with the URL of its WMS (dataset=<name>)
 *   PATH=/<name of a Dir>[/<dir>]  The files and subdirectories of a directory, each file with the URL of its WMS (source=<file>)
 *
 * A <Dir> is a directory on disk, or a directory of Zarr stores on S3 (see S3Lister.h). The answer is JSON:
 * {"result": [{"path": "/adaguc::data/sub", "name": "sub", "leaf": false},
 *             {"path": "/adaguc::data/file.nc", "adaguc": "https://host/adagucserver?source=file.nc&", "name": "file.nc", "leaf": true}]}
 */

/** One line of a listing: a directory (not a leaf) to list next, or a dataset or file (a leaf) with the URL of its WMS */
struct AutoWMSEntry {
  std::string path;
  std::string name;
  std::string adaguc = ""; // Leaf only: the URL of the WMS, ending in &
  bool leaf = false;
};

/**
 * A directory of the listing that the configuration names: the datasets of one or more <Dataset> elements, or a <Dir>.
 * Its name is the path it is listed at, without slashes at its start and end. A name with slashes puts it in folders:
 * mybucket/data is listed as the directory data in the top level directory mybucket.
 */
struct AutoWMSRoot {
  std::string name;
  const CServerConfig::XMLE_Dir *dir = nullptr;                // nullptr for datasets
  std::vector<const CServerConfig::XMLE_Dataset *> datasets = {}; // Empty for a Dir
};

/** The name of the directory with the datasets of the <Dataset> elements without name */
extern const char *AUTOWMS_DATASETS_ROOT;

/**
 * The named directories: the datasets of the <Dataset> elements that are enabled and not hidden, by their name
 * attribute or else together in adaguc::datasets, and the <Dir> elements of <AutoResource> that are not hidden, when it is
 * enabled. A <Dir> is named by its name attribute, or else by the last part of its basedir. A name of a <Dir> that is
 * already taken gets a number added.
 */
std::vector<AutoWMSRoot> getAutoWMSRoots(CServerParams *srvParam);

/** The named directory that a path is in: the one with the longest name that the path is or starts with, or nullptr */
const AutoWMSRoot *findAutoWMSRoot(const std::vector<AutoWMSRoot> &roots, const std::string &path);

/**
 * The folders directly below a path that lead to named directories: for the names mybucket/data and mybucket/datasets
 * the path "" has the folder mybucket, and the path mybucket has the folders data and datasets. In the order of the roots.
 */
std::vector<std::string> getAutoWMSFolders(const std::vector<AutoWMSRoot> &roots, const std::string &path);

/** True for a file that is listed: one with an extension that the server reads */
bool isAutoWMSFileName(const std::string &name);

/** Encodes a value for a URL: all but letters, digits and _.-~ are percent encoded, a space becomes a + */
std::string encodeAutoWMSValue(const std::string &value);

/**
 * Writes the entries as JSON.
 * @param sort Sort them first: directories before leaves, and then by name without regard to case
 */
std::string autoWMSEntriesToJSON(std::vector<AutoWMSEntry> entries, bool sort = true);

class CHandleAutoWMS {
public:
  /**
   * Prints the listing of srvParam->autoWMSPath.
   * @param request The value of REQUEST, in upper case
   * @return 0 on success. Otherwise the exception type tells whether the request is wrong or the path is not found.
   */
  int process(CServerParams *srvParam, const std::string &request);
};

#endif
