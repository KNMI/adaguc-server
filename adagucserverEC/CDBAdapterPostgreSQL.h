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
#ifndef CDBADAPTERPOSTGRESQL_H
#define CDBADAPTERPOSTGRESQL_H

#include <cstdlib>

#include "CPGSQLDB.h"
#include <map>
#include "CDataSource.h"
#include "CServerConfig_CPPXSD.h"
#include "Types/GeoParameters.h"

#define TABLETYPE_TIMESTAMP 1
#define TABLETYPE_INT 2
#define TABLETYPE_DOUBLE 3
#define TABLETYPE_STRING 4

struct DimInfo {
  std::string tableName;
  std::string dataType;
};
typedef struct DimInfo DimInfo;

/** A dimension with a fixed value, used to restrict queries on other dimensions to files with this value */
struct FixedDimensionFilter {
  std::string columnName;
  std::string tableName;
  std::string value;
};

struct GeoOptions {
  double bbox[4];
  int indices[4];
  std::string proj4;
  int level;
};

class CDBAdapterPostgreSQL {
private:
  CPGSQLDB *dataBaseConnection;
  CPGSQLDB *getDataBaseConnection();
  CServerConfig::XMLE_Configuration *configurationObject;
  std::map<std::string, DimInfo> lookupTableNameCacheMap;
  std::map<std::string, std::vector<std::string>> fileListPerTable;

  CDBStore::Store *layerMetaDataStore = nullptr;
  bool layerMetadataTableReady = false;
  int ensureLayerMetadataTable();

public:
  CDBAdapterPostgreSQL();
  ~CDBAdapterPostgreSQL();

  int createDimTableOfType(const char *dimname, const char *tablename, int type);
  int setConfig(CServerConfig::XMLE_Configuration *cfg);

  /**
   * getReferenceTime
   * This function is used to find the most recent forecast_reference_time for a given time.
   * returns a forecast_reference_time value where the difference is smallest between time and referencetime and where the difference between time-referencetime is larger than zero
   * @param netcdfReferenceTimeDimName
   * @param netcdfTimeDimName
   * @param timeValue
   * @param timeTableName
   * @param referenceTimeTableName
   * @return timeValue The value to find the most recent reference time for
   */

  CDBStore::Store *getReferenceTime(const char *netcdfDimName, const char *netcdfTimeDimName, const char *timeValue, const char *timeTableName, const char *tableName);

  /**
   * getClosestDataTimeToSystemTime
   * Returns the closest data time to current system time. Used when time="current" in combination with reference_time.
   * @param netcdfDimName
   * @param tableName
   * @return timeValue;
   */
  CDBStore::Store *getClosestDataTimeToSystemTime(const char *netcdfDimName, const char *tableName);

  std::string getTableNameForPathFilterAndDimension(CDataSource *dataSource);

  /**
   * getTableNameForPathFilterAndDimension
   * Makes use of a lookup table to find the tablename belonging to the filter and path combinations.
   * @param path The path of the layer
   * @param filter The filter of the layer
   * @param dimension The dimension of the layer, can be NULL if not used.
   * @param dataSource The dataSource
   * @return Tablename on succes, throws integer exception on failure.
   */
  std::string getTableNameForPathFilterAndDimension(const std::string &path, const std::string &filter, const char *dimension, CDataSource *dataSource);
  std::map<std::string, DimInfo> getTableNamesForPathFilterAndDimensions(const std::string &path, const std::string &filter, const std::vector<std::string> &dimensions, CDataSource *dataSource);

  void assertLookupTableExists();
  void addToLookupTable(const std::string &path, const std::string &filter, const std::string &dimensionName, const std::string &tableName);
  std::string generateRandomTableName();

  int autoUpdateAndScanDimensionTables(CDataSource *dataSource);
  CDBStore::Store *getMin(const char *name, const char *table);
  CDBStore::Store *getMax(const char *name, const char *table);
  /** Selects a default coordinate from files matching the already resolved dimensions.
   * Returns an empty store when no compatible value exists. The target dimension is excluded from the filters.
   */
  CDBStore::Store *getDefaultDimensionValue(CDataSource *dataSource, const std::string &dimension, bool minimum);
  CDBStore::Store *getMinMax(const char *name, const char *table);
  CDBStore::Store *getBetween(const char *min, const char *max, const char *colname, const char *table, int limit);
  std::string getDimValueForFileName(const char *filename, const char *table);
  CDBStore::Store *getUniqueValuesOrderedByValue(const char *name, int limit, bool orderDescOrAsc, const char *table);
  CDBStore::Store *getUniqueValuesOrderedByIndex(const char *name, int limit, bool orderDescOrAsc, const char *table);
  /** Unique values of a dimension, restricted to the files which match all fixed dimension values. Ordered by value, or by index when orderByIndex is set. */
  CDBStore::Store *getUniqueValuesForFixedDimensions(const std::string &name, bool orderByIndex, const std::string &table, const std::vector<FixedDimensionFilter> &fixedDimensions);

  /**
   * Returns a pointer to a store with files and their corresponding indices
   * @param dataSource: to query
   * @param limit: the max query limit, use -1 to avoid using a limit
   * @param raiseExceptionWhenOverLimit: set to true to raise an exception when limit is reached
   * @return Returns a pointer to a store with files and their corresponding indices
   */
  CDBStore::Store *getFilesAndIndicesForDimensions(CDataSource *dataSource, int limit, bool raiseExceptionWhenOverLimit);

  /**
   * Counts the tiles per tiling level for the viewport (nativeViewPortBBOX) and the requested dimension values of the datasource.
   * A tile which is there for many dimension values, like many time steps, is counted once: this is the number of tiles needed for one image or grid.
   * @param dataSource: to query, queryBBOX and queryLevel are used as set
   * @return The number of tiles per tiling level, level 0 is the source data which is not tiled. Empty when nothing is found.
   */
  std::map<int, int> getNumberOfTilesPerTilingLevel(CDataSource *dataSource);

  /**
   * A file of the layer with the given tiling level, the last one when ordered by path, like getFileNameForLayer does.
   * @param dataSource: the layer, its first dimension table is used
   * @param level: the tiling level, 0 is the source data which is not tiled
   * @return The path, or empty when there is no such file
   */
  std::string getFileOfTilingLevel(CDataSource *dataSource, int level);
  CDBStore::Store *getFilesForIndices(CDataSource *dataSource, size_t *start, size_t *count, ptrdiff_t *stride, int limit);

  CDBStore::Store *getDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *layername);
  int storeDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *layername, const char *netcdfname, const char *ogcname, const char *units);
  int removeDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *layername);

  int dropTable(const char *tablename);
  int checkIfFileIsInTable(const char *tablename, const char *filename);

  int removeFile(const char *tablename, const char *file);
  int removeFilesWithChangedCreationDate(const char *tablename, const char *file, const char *creationDate);
  int setFileInt(const char *tablename, const char *file, int dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions);
  int setFileReal(const char *tablename, const char *file, double dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions);
  int setFileString(const char *tablename, const char *file, const char *dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions);
  int setFileTimeStamp(const char *tablename, const char *file, const char *dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions);
  int addFilesToDataBase();
  int storeLayerMetadataBatch(const char *datasetName, const char *layerName, const std::map<std::string, std::string> &metadata);
  CDBStore::Store *getLayerMetadataStore(const char *datasetName);
  int dropLayerFromLayerMetadataStore(const char *datasetName, const char *layerName);
  bool tryAdvisoryLock(size_t);
  bool advisoryUnLock(size_t);
  f8box getExtent(CDataSource *dataSource);

  std::vector<std::string> getTableNames(CDataSource *dataSource);
};

#endif
