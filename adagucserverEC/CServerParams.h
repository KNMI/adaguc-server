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

#ifndef CServerParams_H
#define CServerParams_H
#include <climits>
#include "Definitions.h"
#include "CServerConfig_CPPXSD.h"
#include "COGCDims.h"
#include "./Types/GeoParameters.h"
#include <tuple>
#include <set>
#include <string>
#include <utility>
#include <vector>

// #define MAX_DIMS 10

#define CSERVERPARAMS_ADAGUCENV_PREFIX "ADAGUCENV_"

/**
 * See http://www.resc.rdg.ac.uk/trac/ncWMS/wiki/WmsExtensions
 */
class CWMSExtensions {
public:
  CWMSExtensions();
  double opacity; // 0 = fully transparent, 100 = fully opaque (default). Only applies to image formats that support partial pixel transparency (e.g. PNG). This parameter is redundant if the client
                  // application can set image opacity (e.g. Google Earth).
  double colorScaleRangeMin;
  double colorScaleRangeMax;
  bool colorScaleRangeSet;
  float numColorBands;
  bool numColorBandsSet;
  bool logScale;
};

#define CSERVERPARAMS_CACHE_CONTROL_OPTION_NOCACHE 0
#define CSERVERPARAMS_CACHE_CONTROL_OPTION_FULLYCACHEABLE 1
#define CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE 2

/**
 * Global server settings, initialized at the start, accesible from almost everywhere
 */
class CServerParams {

private:
  int autoLocalFileResourceEnabled = -1;
  int cacheControlOption = CSERVERPARAMS_CACHE_CONTROL_OPTION_NOCACHE;
  std::string _onlineResource;

public:
  bool Transparent = false;
  bool verbose = false;
  bool showDimensionsInImage = false;
  bool showScaleBarInImage = false;
  bool showNorthArrow = false;
  int dFound_BBOX = 0;
  // WIDTH or HEIGHT was given in the request
  bool dFound_WidthOrHeight = false;
  int imageFormat = IMAGEFORMAT_IMAGEPNG8;
  int imageQuality = 85; // 0-100
  int imageMode = SERVERIMAGEMODE_8BIT;
  int figWidth = -1; // figWidth and figHeight override normal width and height to shape a getfeatureinfo graph
  int figHeight = -1;
  int serviceType = -1;
  int requestType = -1;
  int OGCVersion = -1;
  int WCS_GoNative = -1;
  double dfResX = 0;
  double dfResY = 0;
  double dX = 0;
  double dY = 0;
  bool isTrajectory = false;
  std::vector<f8point> trajectoryCoords;
  std::string Format;
  std::string InfoFormat;
  std::string BGColor;
  std::string responceCrs;
  std::string Styles;
  std::string Style;
  std::string styleSheet;           // STYLESHEET KVP value, decoded
  int styleSheetStyleIndex = -1;    // Index in cfg->Style of the Style from STYLESHEET, used for the (single) layer regardless of STYLES
  std::string autoResourceLocation; // given location by the KVP key source=<value> parameter. Local files only.
  std::string datasetLocation;
  std::string internalAutoResourceLocation; // internalAutoResourceLocation is the internal (resolved, jailed) location, can differ from the given location by the KVP key source=<value> parameter
  std::string autoResourceVariable;         // autoResourceVariable is given by the KVP key variable=<value> parameter.
  std::string autoWMSPath;                  // The directory to list with SERVICE=AUTOWMS, given by the KVP key path=<value>
  bool autoWMSPathIsSet = false;            // An empty path lists the top level directories, no path is an error
  std::string mapTitle;
  std::string mapSubTitle;
  std::string showLegendInImage = "false";
  std::string configFileName;
  std::string JSONP;
  std::vector<OGCURIDims> requestDims;
  std::vector<std::string> requestedLayerNames;

  CWMSExtensions wmsExtensions;
  GeoParameters geoParams;
  CServerConfig configObj;                          // The parsed config object representing the xml structure
  CServerConfig::XMLE_Configuration *cfg = nullptr; // Pointer into configObj when configured.

  /**
   * Function which checks whether logging should be done
   * @return true if logging is enabled
   */
  bool isDebugLoggingEnabled() const;

  /**
   * Function which can be used to check whether automatic resources have been enabled or not
   * The resource can be provided to the ADAGUC service via the KVP parameter "SOURCE=<local file path>"
   * Remote (OpenDAP/HTTP) resources are intentionally not supported (removed: SSRF risk).
   * The function read the config file once, for consecutive checks the value is stored in a variable
   *
   * @return true: AutoResource (local file) is enabled
   */
  bool isAutoResourceEnabled();

  /**
   * Function which can be used to check whether automatic local file reading has been enabled or not
   * The local file path can be provided to the ADAGUC service via the KVP parameter "SOURCE=<path>"
   * The function read the config file once, for consecutive checks the value is stored in a variable
   *
   * @return true: File locations are supported
   */
  bool isAutoLocalFileResourceEnabled();

  /**
   * Check wether the resourcelocation is whithin the servers configured realpath. In the servers configuration a comma separated list of realpaths can be configured.
   * @param resourceLocation The location to check for
   * @param resolvedPath The resolvedPath if a instantiated std::string pointer is given.
   * @return true means valid location
   */
  bool checkResolvePath(const std::string &path, std::string &outputtedResolvedPath);

  /**
   * Adds the buckets of the main configuration, its <S3Bucket> elements.
   *
   * A bucket <S3Bucket name="mybucket" location="https://host/bucket" configpath="config" datapath="data"/> becomes
   *   <Dataset name="mybucket/adaguc::datasets" enabled="true" location="https://host/bucket/config/#mode=s3"/>
   *   <Dir name="mybucket/adaguc::data" basedir="https://host/bucket/data/#mode=zarr,s3"/>   in <AutoResource>, when there is one
   * so its datasets are dataset=mybucket/<name> and its stores source=mybucket/adaguc::data/<path>, and AutoWMS lists
   * mybucket as a top level directory with adaguc::datasets and adaguc::data.
   *
   * The buckets of the directories of the <S3BucketList> elements are not added here: reading these for every request
   * costs time for each bucket. A bucket of a list is named after its file, so the one that a request asks for is found
   * without reading the others, see addS3BucketOfList. What needs them all asks for them with addAllS3BucketsOfLists.
   *
   * Called once, after the main configuration is parsed.
   */
  void addS3Buckets();

  /**
   * Adds the bucket <name> of the <S3BucketList> directories, from the file <name>.xml in the first of them that has it.
   * Nothing happens when there is no such file, when the name cannot be that of a bucket (see isS3BucketListName) or when
   * the bucket was added before. Only the first <S3Bucket> of the file is read, and its name is not used.
   * @param name The name of the bucket, like the first part of dataset=mybucket/radar
   */
  void addS3BucketOfList(const std::string &name);

  /**
   * Adds the bucket of a dataset in a folder, when that folder is a bucket of a <S3BucketList>: mybucket for
   * mybucket/radar or mybucket/radar.xml. Nothing happens for a dataset without folder.
   */
  void addS3BucketOfDataset(const std::string &datasetName);

  /**
   * Adds all buckets of the <S3BucketList> directories that were not added yet, in the order of their file names. For
   * what is not about one bucket: the top level listing of AutoWMS, all datasets for scanning, and a dataset without
   * folder that is not in a <Dataset> of the configuration.
   */
  void addAllS3BucketsOfLists();

private:
  // The names that were looked for in the <S3BucketList> directories, and whether all their buckets were added
  std::set<std::string> s3BucketListNamesRead;
  bool allS3BucketListsRead = false;
  // Adds a bucket. takenFolders are the folders of the <Dataset> elements, to add many buckets without going over these for each.
  void addS3Bucket(const CServerConfig::XMLE_S3Bucket &bucket, std::set<std::string> *takenFolders = nullptr);
  // Adds the bucket in a file of a <S3BucketList>. Returns false when the file is not there.
  bool addS3BucketFile(const std::string &file, const std::string &name, std::set<std::string> *takenFolders = nullptr);

public:

  /**
   * Parses the text of a configuration file and adds it to the configuration.
   * @param configFileData The XML, in which the environment variables are substituted first
   * @param name The name of the file, for messages
   * @return 0 on success
   */
  int parseConfigData(std::string configFileData, const std::string &name);

  /**
   * Get configured online resource
   */
  const std::string &getOnlineResource();

  /**
   * Set online resource
   */
  void setOnlineResource(const std::string &onlineResource);

  /**
   * Determine whether boundingbox y and x are swapped, for example the case with WMS 1.3.0 and EPSG:4326
   * @param projName Optional, can be set to NULL, in that case the global CRS/SRS server setting is used.
   * @return true means that BBOX order is reversed, e.g. y1,x1,y2,x2
   */
  bool checkBBOXXYOrder(const char *projName);

  /**
   * Parses the provided configuration file. Can be called consecutively to extend the internal configuration object.
   * @param pszConfigFile The config file to parse
   * returns zero on success       *
   */
  int parseConfigFile(const std::string &pszConfigFile);

  /**
   * Adds the Style and Legend elements of a STYLESHEET to the configuration, for this request only.
   * Its Style (at most one) is used for the layer, regardless of its name and of STYLES; see styleSheetStyleIndex.
   * A request with a STYLESHEET may only have one layer, CRequest::process_querystring enforces this.
   * Its Legend replaces the configured one with the same name, otherwise it is added with the provided name.
   * The xml may be bare elements or wrapped in <Configuration>, or base64 encoded XML, optionally compressed as raw
   * deflate, zlib or gzip (anything not starting with '<'), see styleSheetToXml in utils/StyleSheetHandler.h.
   * It must pass the allowlist in isAllowedStyleSheet
   * (utils/StyleSheetValidation.h); png files (SymbolInterval file, LegendGraphic value) must be in a symbol directory.
   * returns zero on success
   */
  int applyStyleSheet(const std::string &styleSheetXml);

  /**
   * Returns cache control header
   * mode CSERVERPARAMS_CACHE_CONTROL_OPTION_NOCACHE returns empty string ("")
   * mode CSERVERPARAMS_CACHE_CONTROL_OPTION_SHORTCACHE is for urls which response might change often (shorter max-age)
   * mode CSERVERPARAMS_CACHE_CONTROL_OPTION_FULLYCACHEABLE is fully specified urls
   */
  std::string getResponseHeaders(int mode);

  void setCacheControlOption(int mode) { cacheControlOption = mode; }
  int getCacheControlOption() { return cacheControlOption; }

  /**
   * Returns the fontsize in px for contour lines and classes in the legend
   */
  std::tuple<float, std::string> getContourFont();

  /**
   * Returns the fontsize in px for legend
   */
  std::tuple<float, std::string> getLegendFont();

  bool useMetadataTable();

  bool isEdrEnabled();

  /**
   * Retrieves the position of for the requested legend name in the servers configured legend elements.
   * @param legendName The name of the legend to locate
   * @return The legend index as integer, points to the position in the servers configured legends. Is -1 on failure.
   */
  int getServerLegendIndexByName(const std::string &legendName);

  /**
   * Retrieves the style index in the server configuration by stylename.
   * Returns -1 in case of:
   *  - empty name
   *  - if the name ="default".
   *  - If the style name is not found.
   * @param styleName The name of the style to locate
   * @return The style index as integer, points to the position in the servers configured styles. Is -1 on failure.
   */
  int getServerStyleIndexByName(const std::string &styleName);
};

/**
 * True when the real path (see realpath) is the base directory, which is a real path too, or lies below it.
 * /data/adaguc-data-other is not in /data/adaguc-data.
 */
bool isRealPathInDirectory(const std::string &realPath, const std::string &baseDirectory);

/**
 * True when a file <name>.xml in the directory of a <S3BucketList> is a bucket: a name of letters, digits and _ - : .
 * that does not start with a dot. That is what the name of a dataset allows, and a name from a request stays in the directory.
 */
bool isS3BucketListName(const std::string &name);

/**
 * The <Dataset> and the <Dir> that a <S3Bucket> stands for, see CServerParams::addS3Buckets.
 * @param bucket The bucket. Its name has to be set: for a bucket in a file of a <S3BucketList> that is the name of the file.
 * @param hasDataset Is set to whether there is a Dataset: not for configpath=""
 * @param hasDir Is set to whether there is a Dir: not for datapath=""
 * @returns False when the bucket has no name or its location is not a http(s) URL of a bucket
 */
bool makeS3BucketDatasetAndDir(const CServerConfig::XMLE_S3Bucket &bucket, CServerConfig::XMLE_Dataset &dataset, bool &hasDataset, CServerConfig::XMLE_Dir &dir, bool &hasDir);

/** A relative path without slashes at its start and end, and without empty parts: /a//b/ becomes a/b */
std::string cleanRelativePath(const std::string &path);

/**
 * The folder that the datasets of a <Dataset> are in: its name without the last part, mybucket for the name
 * mybucket/adaguc::datasets. Empty for a <Dataset> without name, or with a name without slash.
 *
 * The datasets of a <Dataset> in a folder are named with the folder in front: dataset=mybucket/<name>. That tells datasets
 * with the same name apart, like those of several buckets.
 */
std::string getDatasetFolder(const CServerConfig::XMLE_Dataset &dataset);

/**
 * Splits the name of a dataset in its folder and its name in that folder, when a <Dataset> of the configuration is in
 * that folder: mybucket/radar is the dataset radar in the folder mybucket.
 * @returns False when the name is not that of a dataset in a folder. The folder is then empty and the name is not changed.
 */
bool splitDatasetFolder(const CServerConfig::XMLE_Configuration *cfg, const std::string &datasetName, std::string &folder, std::string &nameInFolder);

/**
 * Check whether a filepath or urlpath contains valid tokens or not
 * @param path The filepath or urlpath to check
 * @return true on valid, false on invalid
 */
bool checkIfPathHasValidTokens(const std::string &path);

/**
 * Generic function which checks for custom tokens
 * @param path The string sequence to check
 * @param validTokens The string with a list of allowed tokens
 * @return true on valid, false on invalid
 */
bool checkForValidTokens(const std::string &path, const std::string &validTokens);
/**
 * Returns a stringlist with all possible legends available for this Legend config object.
 * This is usually a configured legend element in a layer, or a configured legend element in a style.
 * @param Legend a XMLE_Legend object configured in a style or in a layer
 * @return Pointer to a new stringlist with all possible legend names, must be deleted with delete. Is NULL on failure.
 */
std::vector<std::string> getLegendNames(const std::vector<CServerConfig::XMLE_Legend> &Legend);

/**
 * Checks whether data is restricted or not based on the environment variable ADAGUC_DATARESTRICTION.
 * If not defined or set to FALSE, there are no dataset restrictions. If set to TRUE, dataaccess is restricted for WCS, GFI, metadata and queryinfo.
 * Possible values are: ALLOW_GFI, ALLOW_WCS, ALLOW_METADATA and SHOW_QUERYINFO. Values can be combined by using the | sign without any space.
 *
 * ALLOW_GFI: Allows getFeatureInfo request to work.
 *
 * ALLOW_WCS: Allows dataaccess by the Web Coverage Service.
 *
 * ALLOW_METADATA: Allows to display detailed netcdf header information.
 *
 * SHOW_QUERYINFO: Displays failed queries, if not set "hidden" is shown instead.
 */
int checkDataRestriction();

/**
 * Checks if the string contains valid dimension tokens *
 * returns true if valid, otherwise false
 */
bool checkTimeFormat(const std::string &timeToCheck);
#endif
