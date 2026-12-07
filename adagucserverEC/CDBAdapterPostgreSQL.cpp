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
#include "CDBAdapterPostgreSQL.h"
#include "CServerParams.h"
#include "CDataSource.h"
#include "CDBStore.h"

#include <algorithm>
#include <map>
#include "CDebugger.h"
#include "CServerError.h"
#include "Types/GeoParameters.h"
#include "utils/CRequestUtils.h"
#include "CServerConfig_CPPXSD.h"
#include "CStopWatch.h"
#include "CTime.h"
#include "CDBFileScanner.h"

#define CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP "pathfiltertablelookup_v2_0_23"
static const bool debug = false;

// Table names need to be different between dims like time and height.
//  Therefor create unique tablenames like tablename_time and tablename_height
std::string makeCorrectTableName(const std::string &tableName, const std::string &dimName) {
  return CT::toLowerCase(CT::replace(CT::replace(CT::replace(CT::printf("%s_%s", tableName.c_str(), dimName.c_str()), "-", "_m_"), "+", "_p_"), ".", "_"));
}

CDBAdapterPostgreSQL::CDBAdapterPostgreSQL() {
  if (debug) {
    CDBDebug("CDBAdapterPostgreSQL()");
  }
  dataBaseConnection = NULL;
}

CDBAdapterPostgreSQL::~CDBAdapterPostgreSQL() {
  if (debug) {
    CDBDebug("~CDBAdapterPostgreSQL()");
  }
  if (layerMetaDataStore != nullptr) {
    delete layerMetaDataStore;
    layerMetaDataStore = nullptr;
  }
  if (dataBaseConnection != NULL) {
    dataBaseConnection->close2();
  }
  delete dataBaseConnection;
  dataBaseConnection = NULL;
}

CPGSQLDB *CDBAdapterPostgreSQL::getDataBaseConnection() {
  if (dataBaseConnection == NULL) {
    StopWatch_Measure(">CDBAdapterPostgreSQL::getDataBaseConnection");
    dataBaseConnection = new CPGSQLDB();
    int status = dataBaseConnection->connect(configurationObject->DataBase[0].attr.parameters.c_str());
    if (status != 0) {
      CDBError("Unable to connect to DB");
      return NULL;
    }

    assertLookupTableExists();

    StopWatch_Measure("<CDBAdapterPostgreSQL::getDataBaseConnection");
  }
  return dataBaseConnection;
}

int CDBAdapterPostgreSQL::setConfig(CServerConfig::XMLE_Configuration *cfg) {
  configurationObject = cfg;
  return 0;
}

std::string CDBAdapterPostgreSQL::getDimValueForFileName(const char *filename, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getDimValueForFileName");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return "";
  }

  std::string query = CT::printf("select * from %s where path = '%s' limit 1", table, filename);
  CDBStore::Store *store = DB->queryToStore(query.c_str());
  if (store == NULL || store->records.size() == 0) {
    setExceptionType(InvalidDimensionValue);
    CDBError("Invalid filename value for  %s", filename);
    CDBError("query failed");
    return "";
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getDimValueForFileName");
  std::string dimValue = store->records[0].values.at(1);
  delete store;
  return dimValue;
};

CDBStore::Store *CDBAdapterPostgreSQL::getMax(const char *name, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getMax");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  std::string query = CT::printf("select max(%s) from %s", name, table);
  CDBStore::Store *maxStore = DB->queryToStore(query.c_str());
  if (maxStore == NULL) {
    setExceptionType(InvalidDimensionValue);
    CDBDebug("Unable to find latest timestep from table. Skipping...");
    return NULL;
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getMax");
  return maxStore;
};

CDBStore::Store *CDBAdapterPostgreSQL::getMin(const char *name, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getMin");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }
  std::string query = CT::printf("select min(%s) from %s", name, table);
  CDBStore::Store *maxStore = DB->queryToStore(query.c_str());
  if (maxStore == NULL) {
    setExceptionType(InvalidDimensionValue);
    CDBError("Invalid dimension value for  %s", name);
    CDBError("query failed");
    return NULL;
  }
  StopWatch_Measure(">CDBAdapterPostgreSQL::getMin");
  return maxStore;
};

/**
 * Select one default value from files that match the other selected coordinates.
 * For example, choose a height available in the requested forecast run.
 * @param dataSource Layer settings and requiredDims.
 * @param dimension NetCDF dimension name of the omitted dimension to fill, for example "height".
 * @param minimum Select MIN when true, or MAX when false.
 * @return Returns a new store with one row and one column containing the selected value, or an empty store when no value matches.
 *         Returns nullptr if the connection or SQL query fails. Selects one value for the whole request.
 */
CDBStore::Store *CDBAdapterPostgreSQL::getDefaultDimensionValue(CDataSource *dataSource, const std::string &dimension, bool minimum) {
  /* Example SQL: height is omitted, but reference time and valid time are supplied. Using readable table names instead of the generated names, the SQL is:
    SELECT max(d.hagl)
    FROM height_table d
    INNER JOIN reference_time_table c0 ON d.path = c0.path
    INNER JOIN time_table c1 ON d.path = c1.path
    WHERE d.hagl IS NOT NULL
      AND (c0.forecast_reference_time = '2026-09-08T12:00:00Z')
      AND (c1.time = '2026-09-08T13:00:00Z')
    HAVING count(*) > 0; */

  StopWatch_Measure(">CDBAdapterPostgreSQL::getDefaultDimensionValue");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == nullptr) return nullptr;

  // Find the table for the dimension we are filling in. Select either the min or max value (comes from default="min" or default="max").
  const auto &filePath = dataSource->cfgLayer->FilePath[0];
  const std::string table = getTableNameForPathFilterAndDimension(filePath.elementValue, filePath.attr.filter, dimension.c_str(), dataSource);
  std::string query = CT::printf("SELECT %s(d.%s) FROM %s d ", minimum ? "min" : "max", dimension.c_str(), table.c_str());
  std::string filters = CT::printf("WHERE d.%s IS NOT NULL ", dimension.c_str());

  size_t index = 0;
  for (const auto &dim: dataSource->requiredDims) {
    // Do not filter the dimension we are selecting, dimensions with no value yet, or values * (it doesn't need filtering.)
    if (dim.netCDFDimName == dimension || dim.value.empty()) continue;
    const auto values = CT::split(dim.value, ",");
    if (std::find(values.begin(), values.end(), "*") != values.end()) continue;

    // Each dimension has its own table. Joining by file path makes sure the selected default and the other coordinates belong to the same file.
    const std::string constraintTable = getTableNameForPathFilterAndDimension(filePath.elementValue, filePath.attr.filter, dim.netCDFDimName.c_str(), dataSource);
    const std::string alias = "c" + std::to_string(index++);
    CT::printfconcat(query, "INNER JOIN %s %s ON d.path = %s.path ", constraintTable.c_str(), alias.c_str(), alias.c_str());

    // A list such as "10,20" accepts either value, so join its conditions with OR.
    std::string alternatives;
    for (const auto &value: values) {
      // This is a range on another dimension, such as time=start/end or member=1/10.
      // It limits the files used for MIN/MAX; it is not a range on the omitted dimension.
      const auto bounds = CT::split(value, "/");
      if (bounds.empty()) continue;

      if (!alternatives.empty()) alternatives += " OR ";

      // Escape coordinate values before inserting them into quoted SQL strings.
      const std::string lower = DB->escapeString(bounds[0]);
      if (bounds.size() == 1) {
        CT::printfconcat(alternatives, "%s.%s = '%s'", alias.c_str(), dim.netCDFDimName.c_str(), lower.c_str());
      } else {
        // BETWEEN includes both ends of the range, for example a requested time range.
        const std::string upper = DB->escapeString(bounds[1]);
        CT::printfconcat(alternatives, "%s.%s BETWEEN '%s' AND '%s'", alias.c_str(), dim.netCDFDimName.c_str(), lower.c_str(), upper.c_str());
      }
    }
    // Different dimensions must all match; use AND between their groups of conditions.
    if (!alternatives.empty()) CT::printfconcat(filters, "AND (%s) ", alternatives.c_str());
  }

  // MIN/MAX normally returns one row containing NULL when no files match. HAVING removes that row, so the caller can detect that no default is available.
  query += filters + "HAVING count(*) > 0";

  CDBStore::Store *store = DB->queryToStore(query.c_str());

  StopWatch_Measure("<CDBAdapterPostgreSQL::getDefaultDimensionValue");
  return store;
}

CDBStore::Store *CDBAdapterPostgreSQL::getMinMax(const char *name, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getMinMax");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == nullptr) return nullptr;

  const auto query = CT::printf("select min(%s), max(%s) from %s", name, name, table);
  auto values = DB->queryToStore(query.c_str());
  if (values == nullptr) {
    setExceptionType(InvalidDimensionValue);
    CDBError("Unable to get dimension range for %s", name);
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getMinMax");
  return values;
}

CDBStore::Store *CDBAdapterPostgreSQL::getBetween(const char *min, const char *max, const char *colname, const char *table, int limit) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getBetween");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  std::string query = CT::printf("select path, %s FROM %s WHERE %s between '%s' and '%s' order by %s asc limit %d ", colname, table, colname, min, max, colname, limit);

  CDBStore::Store *maxStore = DB->queryToStore(query.c_str());
  if (maxStore == NULL) {
    setExceptionType(InvalidDimensionValue);
    CDBError("Invalid dimension value for  %s", colname);
    CDBError("query failed");
    return NULL;
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getBetween");
  return maxStore;
};

CDBStore::Store *CDBAdapterPostgreSQL::getUniqueValuesOrderedByValue(const char *name, int limit, bool orderDescOrAsc, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getUniqueValuesOrderedByValue");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  std::string query = CT::printf("select %s from %s group by %s order by %s %s", name, table, name, name, orderDescOrAsc ? "asc" : "desc");
  if (limit > 0) {
    CT::printfconcat(query, " limit %d", limit);
  }
  CDBStore::Store *store = DB->queryToStore(query.c_str());
  if (store == NULL) {
    CDBDebug("Query %s failed", query.c_str());
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getUniqueValuesOrderedByValue");
  return store;
}

CDBStore::Store *CDBAdapterPostgreSQL::getUniqueValuesOrderedByIndex(const char *name, int limit, bool, const char *table) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getUniqueValuesOrderedByIndex");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  std::string query = CT::printf("select distinct %s,dim%s from %s order by dim%s,%s", name, name, table, name, name);
  if (limit > 0) {
    CT::printfconcat(query, " limit %d", limit);
  }
  CDBStore::Store *store = DB->queryToStore(query.c_str());
  StopWatch_Measure("<CDBAdapterPostgreSQL::getUniqueValuesOrderedByIndex");
  return store;
}

CDBStore::Store *CDBAdapterPostgreSQL::getUniqueValuesForFixedDimensions(const std::string &name, bool orderByIndex, const std::string &table,
                                                                         const std::vector<FixedDimensionFilter> &fixedDimensions) {
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }
  std::string where;
  for (const auto &fixedDimension: fixedDimensions) {
    where += where.empty() ? " where " : " and ";
    CT::printfconcat(where, "path in (select path from %s where %s = '%s')", fixedDimension.tableName.c_str(), fixedDimension.columnName.c_str(),
                     DB->escapeString(fixedDimension.value).c_str());
  }
  std::string query = orderByIndex ? CT::printf("select distinct %s,dim%s from %s%s order by dim%s,%s", name.c_str(), name.c_str(), table.c_str(), where.c_str(), name.c_str(), name.c_str())
                                   : CT::printf("select %s from %s%s group by %s order by %s asc", name.c_str(), table.c_str(), where.c_str(), name.c_str(), name.c_str());
  CDBStore::Store *store = DB->queryToStore(query.c_str());
  if (store == NULL) {
    CDBDebug("Query %s failed", query.c_str());
  }
  return store;
}

CDBStore::Store *CDBAdapterPostgreSQL::getReferenceTime(const char *netcdfReferenceTimeDimName, const char *netcdfTimeDimName, const char *timeValue, const char *timeTableName,
                                                        const char *referenceTimeTableName) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getReferenceTime");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }
  // timeValue originates from the client-supplied TIME dimension value in the query string: escape before use in SQL.
  std::string query = CT::printf("select max(forecast_reference_time) from (select %s,%s as age from ( select * from %s)a0 ,( select * from %s where %s = '%s')a1 where a0.path = a1.path )a0",
                                 netcdfReferenceTimeDimName, netcdfTimeDimName, referenceTimeTableName, timeTableName, netcdfTimeDimName, DB->escapeString(timeValue).c_str());

  StopWatch_Measure("<CDBAdapterPostgreSQL::getReferenceTime");
  return DB->queryToStore(query.c_str());
};

CDBStore::Store *CDBAdapterPostgreSQL::getClosestDataTimeToSystemTime(const char *netcdfDimName, const char *tableName) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getClosestDataTimeToSystemTime");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }
  std::string query = CT::printf("SELECT %s,abs(EXTRACT(EPOCH FROM (to_timestamp(%s) - now()))) as t from %s order by t asc limit 1", netcdfDimName, netcdfDimName, tableName);

  StopWatch_Measure("<CDBAdapterPostgreSQL::getClosestDataTimeToSystemTime");
  return DB->queryToStore(query.c_str());
};

CDBStore::Store *CDBAdapterPostgreSQL::getFilesForIndices(CDataSource *dataSource, size_t *start, size_t *count, ptrdiff_t *, int) {
  if (debug) {
    CDBDebug("getFilesForIndices");
  }
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  std::string queryOrderedDESC = CT::printf("select a0.path");
  std::string query;
  for (auto &requiredDim: dataSource->requiredDims) {
    CT::printfconcat(queryOrderedDESC, ",%s,dim%s", requiredDim.netCDFDimName.c_str(), requiredDim.netCDFDimName.c_str());
  }

  queryOrderedDESC += " from ";

  if (debug) {
    CDBDebug("%s", queryOrderedDESC.c_str());
  }

  // Find all tables belonging to given path, filter, and dimensions
  std::vector<std::string> dims;
  dims.reserve(dataSource->requiredDims.size());
  for (const auto &dim: dataSource->requiredDims) {
    dims.push_back(CT::toLowerCase(dim.netCDFDimName));
  }
  std::map<std::string, DimInfo> mapping = getTableNamesForPathFilterAndDimensions(dataSource->cfgLayer->FilePath[0].elementValue, dataSource->cfgLayer->FilePath[0].attr.filter, dims, dataSource);

  // Compose the query
  for (size_t i = 0; i < dataSource->requiredDims.size(); i++) {
    std::string netCDFDimName = dataSource->requiredDims[i].netCDFDimName;
    std::string tableName = mapping[netCDFDimName].tableName;

    std::string subQuery = CT::printf("(select path,dim%s,%s from %s ", netCDFDimName.c_str(), netCDFDimName.c_str(), tableName.c_str());

    CT::printfconcat(subQuery, "ORDER BY %s ASC limit %zu offset %zu)a%zu ", netCDFDimName.c_str(), count[i], start[i], i);
    if (i < dataSource->requiredDims.size() - 1) subQuery += ',';
    queryOrderedDESC += subQuery;
  }

  if (debug) {
    CDBDebug("%s", queryOrderedDESC.c_str());
  }
  // Join by path
  if (dataSource->requiredDims.size() > 1) {
    queryOrderedDESC += " where a0.path=a1.path";
    for (size_t i = 2; i < dataSource->requiredDims.size(); i++) {
      CT::printfconcat(queryOrderedDESC, " and a0.path=a%zu.path", i);
    }
  }
  if (debug) {
    CDBDebug("%s", queryOrderedDESC.c_str());
  }

  query = CT::printf("select distinct * from (%s)T order by ", queryOrderedDESC.c_str());
  query += dataSource->requiredDims[0].netCDFDimName;
  for (size_t i = 1; i < dataSource->requiredDims.size(); i++) {
    CT::printfconcat(query, ",%s", dataSource->requiredDims[i].netCDFDimName.c_str());
  }

  // Execute the query

  if (debug) {
    CDBDebug("%s", query.c_str());
  }

  CDBStore::Store *store = NULL;
  try {
    store = DB->queryToStore(query.c_str(), true);
  } catch (int e) {
    if ((checkDataRestriction() & SHOW_QUERYINFO) == false) query = ("hidden");
    setExceptionType(InvalidDimensionValue);
    CDBError("Invalid dimension value for layer %s", dataSource->cfgLayer->Name[0].elementValue.c_str());
    CDBDebug("Query failed with code %d (%s)", e, query.c_str());
    return NULL;
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getFilesForIndices");
  return store;
}

/**
 * The FROM and WHERE part of a query for the files of a datasource: the tables of its dimensions, the tiling level and
 * viewport (queryLevel, queryBBOX and nativeViewPortBBOX) and the requested dimension values.
 */
static std::string makeFromAndWhereForDimensions(CDataSource *dataSource, const std::map<std::string, DimInfo> &mapping, CPGSQLDB *DB) {
  // Create a mapping for filtering where key=dimension name, value=requested dimension value(s)
  std::map<std::string, std::vector<std::string>> requestedDimMap;
  for (const auto &dim: dataSource->requiredDims) {
    requestedDimMap[dim.netCDFDimName] = CT::split(dim.value, ",");
  }

  std::string query;
  int i = 0;
  for (const auto &m: mapping) {
    if (i == 0) {
      CT::printfconcat(query, " FROM %s t1 ", m.second.tableName.c_str());
    } else {
      CT::printfconcat(query, "INNER JOIN %s t%d ON t1.path = t%d.path ", m.second.tableName.c_str(), i + 1, i + 1);
    }
    i++;
  }

  // Filter on tiling bounding box (or not)
  query += "WHERE ";
  if (dataSource->queryBBOX) {

    // Specific tile level
    if (dataSource->queryLevel != -1) {
      CT::printfconcat(query, "t1.adaguctilinglevel = %d and ", dataSource->queryLevel);
    }

    double xminB = std::min(dataSource->nativeViewPortBBOX.right, dataSource->nativeViewPortBBOX.left);
    double xmaxB = std::max(dataSource->nativeViewPortBBOX.right, dataSource->nativeViewPortBBOX.left);
    double yminB = std::min(dataSource->nativeViewPortBBOX.top, dataSource->nativeViewPortBBOX.bottom);
    double ymaxB = std::max(dataSource->nativeViewPortBBOX.top, dataSource->nativeViewPortBBOX.bottom);
    // With %.15g also small coordinates keep their precision, like the radians of a geostationary projection.
    CT::printfconcat(query, " not (t1.minx > %.15g or t1.maxx < %.15g or t1.miny > %.15g or t1.maxy < %.15g)", xmaxB, xminB, ymaxB, yminB);
  } else {
    // All results
    if (dataSource->queryLevel == -1) {
      query += "TRUE ";
    } else {
      CT::printfconcat(query, "t1.adaguctilinglevel = %d ", dataSource->queryLevel);
    }
  }

  // Filter on the requested dimensions
  for (const auto &m: mapping) {
    const char *dimName = m.first.c_str();
    std::string whereStatement;
    std::vector<std::string> requestedDimVals = requestedDimMap[m.first];

    for (const auto &requestedDimVal: requestedDimVals) {
      if (requestedDimVal == "*") continue;

      if (whereStatement.length() > 0) {
        whereStatement += " OR ";
      }

      std::vector<std::string> dimVals = CT::split(requestedDimVal, "/");
      // dimVals come from the client-supplied dimension value in the query string: escape before use in SQL.
      if (dimVals.size() == 1) {
        CT::printfconcat(whereStatement, "%s = '%s'", dimName, DB->escapeString(dimVals[0]).c_str());
      } else {
        // Find value within range of dimVals[0] and dimVals[1] using between statement.
        CT::printfconcat(whereStatement, "%s BETWEEN '%s' AND '%s' ", dimName, DB->escapeString(dimVals[0]).c_str(), DB->escapeString(dimVals[1]).c_str());
      }
    }
    if (!whereStatement.empty()) {
      CT::printfconcat(query, "AND (%s) ", whereStatement.c_str());
    }
  }
  return query;
}

CDBStore::Store *CDBAdapterPostgreSQL::getFilesAndIndicesForDimensions(CDataSource *dataSource, int limit, bool raiseExceptionWhenOverLimit) {
  /*
  Build query to find combination of file paths and dimensions, by filtering on requested dimensions. Query has following form:

    SELECT DISTINCT t1.path, <dimension 1 name>, dim<dimension 1 name>, ... FROM <table> t1
    INNER JOIN <table for dimension n> tn ON t1.path = tn.path ...
    WHERE <adaguc tiling query> AND <dimension 1 filter> ...
    ORDER BY <dimensions> LIMIT <limit>

  Returns the DBStore of this query.
  */

  StopWatch_Measure(">CDBAdapterPostgreSQL::getFilesAndIndicesForDimensions");
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    return NULL;
  }

  if (dataSource->requiredDims.size() == 0) {
    CDBError("Unable to do getFilesAndIndicesForDimensions, this datasource has no dimensions: dataSource->requiredDims.size()==0");
    return NULL;
  }

  // Find all tables belonging to given path, filter and dimensions
  std::vector<std::string> dims;
  dims.reserve(dataSource->requiredDims.size());
  for (const auto &dim: dataSource->requiredDims) {
    dims.push_back(CT::toLowerCase(dim.netCDFDimName));
  }
  std::map<std::string, DimInfo> mapping = getTableNamesForPathFilterAndDimensions(dataSource->cfgLayer->FilePath[0].elementValue, dataSource->cfgLayer->FilePath[0].attr.filter, dims, dataSource);

  if (debug) {
    for (const auto &m: mapping) {
      CDBDebug("Will query dim=%s -> tablename=%s", m.first.c_str(), m.second.tableName.c_str());
    }
  }

  std::string query = CT::printf("SELECT DISTINCT t1.path");
  for (const auto &dim: dims) {
    CT::printfconcat(query, ", %s, dim%s", dim.c_str(), dim.c_str());
  }

  CT::printfconcat(query, ",t1.adaguctilinglevel");

  query += makeFromAndWhereForDimensions(dataSource, mapping, DB);

  // Order and limit query
  CT::printfconcat(query, "ORDER BY %s", dataSource->requiredDims[0].netCDFDimName.c_str());
  for (size_t i = 1; i < dataSource->requiredDims.size(); i++) {
    CT::printfconcat(query, ", %s", dataSource->requiredDims[i].netCDFDimName.c_str());
  }

  if (limit > 0) {
    if (raiseExceptionWhenOverLimit) {
      // We limit on `maxquery limit` + 1 and we'll check if we reached it later
      CT::printfconcat(query, " LIMIT %d", limit + 1);
    } else {
      CT::printfconcat(query, " LIMIT %d", limit);
    }
  }

  // Execute the query
  CDBStore::Store *store = NULL;
  try {
    store = DB->queryToStore(query.c_str(), true);
  } catch (int e) {
    if ((checkDataRestriction() & SHOW_QUERYINFO) == false) query = ("hidden");
    CDBDebug("Query failed with code %d (%s)", e, query.c_str());
    return NULL;
  }
  if (raiseExceptionWhenOverLimit && limit > 0) {
    if (int(store->records.size()) > limit) {
      delete store;
      CDBError("Requested data exceeded maxquerylimit=%d", limit);
      throw UnprocessableEntity;
    }
  }

  StopWatch_Measure("<CDBAdapterPostgreSQL::getFilesAndIndicesForDimensions");
  return store;
}

std::map<int, int> CDBAdapterPostgreSQL::getNumberOfTilesPerTilingLevel(CDataSource *dataSource) {
  /*
  Counts the tiles in the viewport per tiling level. A tile is counted once, also when it is there for many dimension values,
  like for many time steps: tiles of the same level and extent are the same tile. Query has following form:

    SELECT level, count(*) FROM (
      SELECT DISTINCT t1.adaguctilinglevel AS level, t1.minx, t1.miny, t1.maxx, t1.maxy FROM <table> t1
      INNER JOIN <table for dimension n> tn ON t1.path = tn.path ...
      WHERE <adaguc tiling query> AND <dimension 1 filter> ...
    ) tiles GROUP BY level ORDER BY level
  */
  std::map<int, int> numberOfTilesPerLevel;
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL || dataSource->requiredDims.size() == 0) {
    return numberOfTilesPerLevel;
  }

  std::vector<std::string> dims;
  dims.reserve(dataSource->requiredDims.size());
  for (const auto &dim: dataSource->requiredDims) {
    dims.push_back(CT::toLowerCase(dim.netCDFDimName));
  }
  std::map<std::string, DimInfo> mapping = getTableNamesForPathFilterAndDimensions(dataSource->cfgLayer->FilePath[0].elementValue, dataSource->cfgLayer->FilePath[0].attr.filter, dims, dataSource);

  std::string query = "SELECT level, count(*) FROM (SELECT DISTINCT t1.adaguctilinglevel AS level, t1.minx, t1.miny, t1.maxx, t1.maxy";
  query += makeFromAndWhereForDimensions(dataSource, mapping, DB);
  query += ") tiles GROUP BY level ORDER BY level";

  CDBStore::Store *store = NULL;
  try {
    store = DB->queryToStore(query.c_str(), true);
  } catch (int e) {
    if ((checkDataRestriction() & SHOW_QUERYINFO) == false) query = ("hidden");
    CDBDebug("Query failed with code %d (%s)", e, query.c_str());
    return numberOfTilesPerLevel;
  }
  if (store == NULL) {
    return numberOfTilesPerLevel;
  }
  for (const auto &record: store->records) {
    numberOfTilesPerLevel[std::stoi(record.get(0))] = std::stoi(record.get(1));
  }
  delete store;
  return numberOfTilesPerLevel;
}

std::string CDBAdapterPostgreSQL::getFileOfTilingLevel(CDataSource *dataSource, int level) {
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL || dataSource->cfgLayer->Dimension.size() == 0) {
    return "";
  }
  std::string tableName;
  try {
    tableName = getTableNameForPathFilterAndDimension(dataSource);
  } catch (int e) {
    return "";
  }
  std::string query = CT::printf("select path from %s where adaguctilinglevel = %d order by path desc limit 1", tableName.c_str(), level);
  CDBStore::Store *store = DB->queryToStore(query.c_str());
  if (store == NULL) {
    return "";
  }
  std::string path = store->records.size() > 0 ? store->records[0].get(0) : "";
  delete store;
  return path;
}

int CDBAdapterPostgreSQL::autoUpdateAndScanDimensionTables(CDataSource *dataSource) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::autoUpdateAndScanDimensionTables");
  CServerParams *srvParams = dataSource->srvParams;
  CServerConfig::XMLE_Layer *cfgLayer = dataSource->cfgLayer;
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  if (debug) {
    CDBDebug("[checkDimTables]");
  }
  bool tableNotFound = false;
  bool fileNeedsUpdate = false;
  std::string dimName;

  // Find all tables belonging to given path, filter, and dimensions
  std::vector<std::string> dims;
  dims.reserve(cfgLayer->Dimension.size());
  for (const auto &dim: cfgLayer->Dimension) {
    dims.push_back(CT::toLowerCase(dim.attr.name));
  }
  std::map<std::string, DimInfo> mapping = getTableNamesForPathFilterAndDimensions(cfgLayer->FilePath[0].elementValue, cfgLayer->FilePath[0].attr.filter, dims, dataSource);

  for (const auto &m: mapping) {
    dimName = m.first;

    std::string query = CT::printf("select path,filedate,%s from %s limit 1", dimName.c_str(), m.second.tableName.c_str());
    CDBStore::Store *store = dataBaseConnection->queryToStore(query.c_str());
    if (store == NULL) {
      tableNotFound = true;
      CDBDebug("No table found for dimension %s", dimName.c_str());
    } else if (store->records.size() == 0) {
      tableNotFound = true;
      CDBDebug("No records in table found for dimension %s", dimName.c_str());
    }

    if (tableNotFound == false) {
      if (srvParams->isAutoLocalFileResourceEnabled() == true) {
        try {
          const auto databaseTime = makeIsoStringFromDbString(store->records[0].values.at(1));
          const auto fileDate = makeIsoStringFromDbString(getFileDate(store->records[0].values.at(0)));

          if (databaseTime != fileDate) {
            CDBDebug("Table was found, %s ~ %s : %d", fileDate.c_str(), databaseTime.c_str(), databaseTime == fileDate);
            fileNeedsUpdate = true;
          }

        } catch (int e) {
          CDBDebug("Unable to get filedate from database, error: %s", CDBStore::getErrorMessage(e).c_str());
          fileNeedsUpdate = true;
        }
      }
    }

    delete store;
    if (tableNotFound || fileNeedsUpdate) break;
  }

  if (fileNeedsUpdate == true) {
    // Recreate table
    if (srvParams->isAutoLocalFileResourceEnabled() == true) {
      for (auto &m: mapping) {
        dimName = m.first;

        CDBFileScanner::markTableDirty(m.second.tableName);
        std::string query = CT::printf("drop table %s", m.second.tableName.c_str());
        CDBDebug("Try to %s for %s", query.c_str(), dimName.c_str());
        dataBaseConnection->query(query.c_str());
      }
      tableNotFound = true;
    }
  }

  if (tableNotFound) {
    if (srvParams->isAutoLocalFileResourceEnabled() == true) {

      CDBDebug("Updating database");
      int status = CDBFileScanner::updatedb(dataSource, "", "", 0);
      if (status != 0) {
        CDBError("Could not update db for: %s", cfgLayer->Name[0].elementValue.c_str());
        return 2;
      }
    } else {
      CDBDebug("No table found for dimension %s and autoresource is disabled", dimName.c_str());
      return 1;
    }
  }
  if (debug) {
    CDBDebug("[/checkDimTables]");
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::autoUpdateAndScanDimensionTables");
  return 0;
}

std::string getLookupIdentifier(const std::string &path, const std::string &filter, const std::string &dimension) {
  return CT::printf("lookuptable/%s/%s/%s", path.c_str(), filter.c_str(), dimension.c_str());
}

void CDBAdapterPostgreSQL::assertLookupTableExists() {
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    CDBError("Unable to connect to DB");
    throw 1;
  }

  std::string tableColumns("path varchar (511), filter varchar (511), dimension varchar (511), tablename varchar (63), UNIQUE (path,filter,dimension) ");
  int status = DB->checkTable(CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP, tableColumns.c_str());
  if (status == 1) {
    CDBError("FAIL: Table %s could not be created: %s", CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP, tableColumns.c_str());
    CDBError("Error: %s", DB->getError().c_str());
    throw(1);
  }
}

void CDBAdapterPostgreSQL::addToLookupTable(const std::string &path, const std::string &filter, const std::string &dimensionName, const std::string &tableName) {
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    CDBError("Unable to connect to DB");
    throw(1);
  }

  std::string query =
      CT::printf("INSERT INTO %s values (E'P_%s', E'F_%s', E'%s', E'%s')", CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP, path.c_str(), filter.c_str(), dimensionName.c_str(), tableName.c_str());
  int status = DB->query(query.c_str());
  if (status != 0) {
    CDBError("Unable to insert records in lookup table: \"%s\"", query.c_str());
    throw(1);
  }
}

std::string CDBAdapterPostgreSQL::generateRandomTableName() {
  std::string tableName = CT::printf("t%s_%s", CTime::currentDateTime().c_str(), CT::randomString(20).c_str());

  tableName = CT::replace(tableName, ".", "");
  tableName = CT::replace(tableName, ":", "");
  tableName = CT::replace(tableName, "-", "");
  tableName = CT::replace(tableName, "Z", "");
  tableName = CT::toLowerCase(tableName);

  return tableName;
}

std::vector<std::string> CDBAdapterPostgreSQL::getTableNames(CDataSource *dataSource) {
  std::vector<std::string> tableList;
  // If config has a hardcoded db table name for layer, use it too
  if (dataSource->cfgLayer->DataBaseTable.size() == 1) {
    std::string tableName = dataSource->cfgLayer->DataBaseTable[0].elementValue;
    for (const auto &cfgDimension: dataSource->cfgLayer->Dimension) {
      std::string dimString = CT::toLowerCase(cfgDimension.attr.name);
      std::string correctedTableName = makeCorrectTableName(tableName, dimString);
      tableList.push_back(correctedTableName);
      CDBDebug("Adding custom table %s", correctedTableName.c_str());
    }
  }

  // And include all other possible tables from the lookup.
  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    CDBError("Unable to connect to DB");
    throw(1);
  }
  auto path = dataSource->cfgLayer->FilePath[0].elementValue;
  auto filter = dataSource->cfgLayer->FilePath[0].attr.filter;
  // Only select tables which really exist in the database by looking it up in pg_tables.
  std::string query = CT::printf("select p.tablename from pg_tables inner join %s as p on pg_tables.tablename = p.tablename where path=E'P_%s' AND filter=E'F_%s';",
                                 CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP, path.c_str(), filter.c_str());
  CDBStore::Store *tableNameStore = DB->queryToStore(query.c_str());
  if (tableNameStore != NULL) {
    for (auto &record: tableNameStore->records) {
      tableList.push_back(record.get("tablename"));
    }
  }
  delete tableNameStore;

  return tableList;
}

std::map<std::string, DimInfo> CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions(const std::string &path, const std::string &filter, const std::vector<std::string> &dimensions,
                                                                                             CDataSource *dataSource) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions");
  /*
    Given a path to a netcdf file, a filter, and a vector of requested dimensions, return a mapping of dimension name -> dimension table

    This information can be fetched from multiple areas, which means this function does the following:
    - Use hardcoded database table name if it appears in the configuration
    - Else, check if the requested dimension(s) appear(s) in the `lookupTableNameCache`
    - If no mapping found for all requested dimensions, check if the requested dimensions are in the sql lookup table
    - If the mapping is not complete, fill the lookuptable
  */

  std::map<std::string, DimInfo> mapping;

  // If config has a hardcoded db table name for layer, use it
  if (dataSource->cfgLayer->DataBaseTable.size() == 1) {
    for (auto &dim: dimensions) {
      std::string tableName = dataSource->cfgLayer->DataBaseTable[0].elementValue;
      std::string correctedTableName = makeCorrectTableName(tableName, dim);
      mapping[dim] = {correctedTableName, ""};
    }
    StopWatch_Measure("<CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions");
    return mapping;
  }

  // Check in lookupTableNameCache
  bool done = true;
  for (const auto &dim: dimensions) {
    std::string lookupIdentifier = getLookupIdentifier(path, filter, dim);
    std::map<std::string, DimInfo>::iterator it = lookupTableNameCacheMap.find(lookupIdentifier);

    if (it != lookupTableNameCacheMap.end()) {
      mapping[dim].tableName = (*it).second.tableName;
      mapping[dim].dataType = (*it).second.dataType;
    } else {
      mapping[dim].tableName = "";
      done = false;
    }
  }

  // We've found all requested dimensions in the lookupTableNameCache. No need to update the lookup table, we're done!
  if (done) {
    StopWatch_Measure("<CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions");
    return mapping;
  }

  CPGSQLDB *DB = getDataBaseConnection();
  if (DB == NULL) {
    CDBError("Unable to connect to DB");
    throw(1);
  }

  // Query the lookup table once for the requested dimension(s)
  // FIXME: query only params that are not in lookup cache
  std::string dimList;
  for (const auto &dim: dimensions) {
    CT::printfconcat(dimList, "E'%s'", dim.c_str());
    if (&dim != &dimensions.back()) dimList += ", ";
  }

  // Select the tablename, dimension from the lookup table, and select the dimension's data type via postgres (similar to information_schema.columns except faster)

  auto query = CT::printf("SELECT p.tablename, p.dimension, (SELECT format_type(a.atttypid, a.atttypmod) AS data_type FROM pg_attribute a JOIN pg_class b ON (a.attrelid=b.relfilenode) WHERE "
                          "b.relname=p.tablename and a.attname=p.dimension and a.attstattarget=-1) FROM %s p WHERE path=E'P_%s' AND filter=E'F_%s' AND dimension IN (%s)",
                          CDBAdapterPostgreSQL_PATHFILTERTABLELOOKUP, path.c_str(), filter.c_str(), dimList.c_str());
  CDBStore::Store *tableDimStore = DB->queryToStore(query.c_str());
  if (tableDimStore == nullptr) {
    throw 1;
  }
  for (auto &record: tableDimStore->records) {
    std::string dim = record.get("dimension");

    if (mapping[dim].tableName.length() == 0) {
      mapping[dim].tableName = record.get("tablename");
      mapping[dim].dataType = record.get("data_type");

      // Found tablename in SQL lookup table, also add to the lookupTableNameCacheMap
      std::string lookupIdentifier = getLookupIdentifier(path, filter, dim);
      DimInfo d = {mapping[dim].tableName, mapping[dim].dataType};
      lookupTableNameCacheMap[lookupIdentifier] = d;
    }
  }

  // Found all tablenames for requested dimensions in lookup table
  size_t found = tableDimStore->records.size();
  delete tableDimStore;
  if (found == mapping.size()) {
    StopWatch_Measure("<CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions");
    return mapping;
  }

  // We're missing tables for the requested dimensions. Create the missing tables, and add to cache and lookup table
  for (auto &m: mapping) {
    if (!m.second.tableName.empty()) continue;

    std::string tableName = generateRandomTableName();

    addToLookupTable(path, filter, m.first, tableName);
    std::string lookupIdentifier = getLookupIdentifier(path, filter, m.first);
    DimInfo d = {tableName, m.second.dataType};
    lookupTableNameCacheMap[lookupIdentifier] = d;
    mapping[m.first] = d;
  }

  StopWatch_Measure("<CDBAdapterPostgreSQL::getTableNamesForPathFilterAndDimensions");
  return mapping;
}

std::string CDBAdapterPostgreSQL::getTableNameForPathFilterAndDimension(CDataSource *dataSource) {
  if (dataSource->cfgLayer->Dimension.size() == 0) {
    CDBError("Unable to getTableNameForPathFilterAndDimension");
    throw __LINE__;
  }
  const char *pszDimName = dataSource->cfgLayer->Dimension[0].attr.name.c_str();
  return getTableNameForPathFilterAndDimension(dataSource->cfgLayer->FilePath[0].elementValue, dataSource->cfgLayer->FilePath[0].attr.filter, pszDimName, dataSource);
}

std::string CDBAdapterPostgreSQL::getTableNameForPathFilterAndDimension(const std::string &path, const std::string &filter, const char *dimension, CDataSource *dataSource) {
  // This is now a wrapper which calls `getTableNamesForPathFilterAndDimensions` directly for a single dimension.
  StopWatch_Measure(">CDBAdapterPostgreSQL::getTableNameForPathFilterAndDimension");

  std::string dimString = CT::toLowerCase(dimension != nullptr ? dimension : "");
  std::vector<std::string> dims{dimString};

  std::map<std::string, DimInfo> mapping = getTableNamesForPathFilterAndDimensions(path, filter, dims, dataSource);
  if (debug) {
    CDBDebug("Using getTableNamesForPathFilterAndDimensions, found mapping %s -> %s", dimension, mapping[dimString].tableName.c_str());
  }

  StopWatch_Measure("<CDBAdapterPostgreSQL::getTableNameForPathFilterAndDimension");
  return mapping[dimString].tableName;
}

CDBStore::Store *CDBAdapterPostgreSQL::getDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *layername) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getDimensionInfoForLayerTableAndLayerName");
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return NULL;
  }

  std::string query = CT::printf("SELECT * FROM autoconfigure_dimensions where layerid=E'%s_%s'", layertable, layername);
  CDBStore::Store *store = dataBaseConnection->queryToStore(query.c_str());
  if (store == NULL) {
    CDBDebug("No dimension info stored for %s", layername);
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::getDimensionInfoForLayerTableAndLayerName");
  return store;
}

int CDBAdapterPostgreSQL::storeDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *layername, const char *netcdfname, const char *ogcname, const char *units) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::storeDimensionInfoForLayerTableAndLayerName");
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string tableColumns("layerid varchar (255), ncname varchar (255), ogcname varchar (255), units varchar (255)");

  int status = dataBaseConnection->checkTable("autoconfigure_dimensions", tableColumns.c_str());
  if (status == 1) {
    CDBError("\nFAIL: Table autoconfigure_dimensions could not be created: %s", tableColumns.c_str());
    throw(__LINE__);
  }

  std::string query = CT::printf("INSERT INTO autoconfigure_dimensions values (E'%s_%s',E'%s',E'%s',E'%s')", layertable, layername, netcdfname, ogcname, units);
  status = dataBaseConnection->query(query.c_str());
  if (status != 0) {
    CDBError("Unable to insert records: \"%s\"", query.c_str());
    throw(__LINE__);
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::storeDimensionInfoForLayerTableAndLayerName");
  return 0;
}

int CDBAdapterPostgreSQL::removeDimensionInfoForLayerTableAndLayerName(const char *layertable, const char *) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::removeDimensionInfoForLayerTableAndLayerName");
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }
  std::string query = CT::printf("delete FROM autoconfigure_dimensions where layerid like E'%s%%'", layertable);
  int status = dataBaseConnection->query(query.c_str());
  StopWatch_Measure("<CDBAdapterPostgreSQL::removeDimensionInfoForLayerTableAndLayerName");
  return status;
}

int CDBAdapterPostgreSQL::dropTable(const char *tablename) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::dropTable");

  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string query = CT::printf("drop table %s", tablename);
  if (dataBaseConnection->query(query.c_str()) != 0) {
    CDBError("Query %s failed", query.c_str());
    return 1;
  }
  if (std::string(tablename) == "layermetadata") {
    layerMetadataTableReady = false;
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::dropTable");
  return 0;
}

int CDBAdapterPostgreSQL::createDimTableOfType(const char *dimname, const char *tablename, int type) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::createDimTableOfType");

  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string tableColumns("path varchar (511)");
  // 12345678901234567890
  // 0000-00-00T00:00:00Z

  if (type == TABLETYPE_TIMESTAMP) CT::printfconcat(tableColumns, ", %s varchar (20), dim%s int", dimname, dimname);
  if (type == TABLETYPE_STRING) CT::printfconcat(tableColumns, ", %s varchar (64), dim%s int", dimname, dimname);
  if (type == TABLETYPE_DOUBLE) CT::printfconcat(tableColumns, ", %s double precision, dim%s int", dimname, dimname);
  if (type == TABLETYPE_INT) CT::printfconcat(tableColumns, ", %s int, dim%s int", dimname, dimname);
  tableColumns += ", filedate timestamp";

  // New since 2016-02-15 projection information and level
  tableColumns += ", adaguctilinglevel int";
  tableColumns += ", minx real, miny real, maxx real, maxy real";
  tableColumns += ", startx int, starty int, countx int, county int";

  CT::printfconcat(tableColumns, ", PRIMARY KEY (path, %s)", dimname);

  int status = dataBaseConnection->checkTable(tablename, tableColumns.c_str());
  StopWatch_Measure("<CDBAdapterPostgreSQL::createDimTableOfType");
  if (status == 2) {
    CDBDebug("New table created: Set indexes");
    int status = 0;
    /* Create index on dimension */
    std::string query = CT::printf("CREATE INDEX idxdim%s on %s (%s)", tablename, tablename, dimname);
    status = dataBaseConnection->query(query.c_str());
    if (status != 0) {
      CDBDebug("Warning: Unable to create index [%s]", query.c_str());
    }
  }
  return status;
}

int CDBAdapterPostgreSQL::checkIfFileIsInTable(const char *tablename, const char *filename) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::checkIfFileIsInTable");
  int fileIsOK = 1;
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string query = CT::printf("select path from %s where path = '%s' limit 1", tablename, filename);
  CDBStore::Store *pathValues = dataBaseConnection->queryToStore(query.c_str());
  if (pathValues == NULL) {
    CDBError("Query failed");
    throw(__LINE__);
  }
  if (pathValues->records.size() == 1) {
    fileIsOK = 0;
  } else {
    fileIsOK = 1;
  }
  delete pathValues;
  StopWatch_Measure("<CDBAdapterPostgreSQL::checkIfFileIsInTable");
  return fileIsOK;
}

int CDBAdapterPostgreSQL::removeFile(const char *tablename, const char *file) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::removeFile");
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string query = CT::printf("delete from %s where path = '%s';", tablename, file);
  int status = dataBaseConnection->query(query.c_str());
  if (status != 0) {
    CDBWarning("Note:removeFile failed");
  }

  StopWatch_Measure("<CDBAdapterPostgreSQL::removeFile");
  return 0;
}

int CDBAdapterPostgreSQL::removeFilesWithChangedCreationDate(const char *tablename, const char *file, const char *creationDate) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::removeFilesWithChangedCreationDate");
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string query = CT::printf("delete from %s where path = '%s' and (filedate != '%s' or filedate is NULL)", tablename, file, creationDate);
  int status = dataBaseConnection->query(query.c_str());
  if (status != 0) {
    throw(__LINE__);
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::removeFilesWithChangedCreationDate");
  return 0;
}

int CDBAdapterPostgreSQL::setFileInt(const char *tablename, const char *file, int dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions) {
  std::string values = CT::printf("('%s',%d,'%d','%s','%d','%f','%f','%f','%f','%d','%d','%d','%d')", file, dimvalue, dimindex, filedate, geoOptions->level, geoOptions->bbox[0], geoOptions->bbox[1],
                                  geoOptions->bbox[2], geoOptions->bbox[3], geoOptions->indices[0], geoOptions->indices[1], geoOptions->indices[2], geoOptions->indices[3]);
  if (debug) {
    CDBDebug("Adding INT %s", values.c_str());
  }
  fileListPerTable[tablename].push_back(values);
  return 0;
}
int CDBAdapterPostgreSQL::setFileReal(const char *tablename, const char *file, double dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions) {
  std::string values = CT::printf("('%s',%f,'%d','%s','%d','%f','%f','%f','%f','%d','%d','%d','%d')", file, dimvalue, dimindex, filedate, geoOptions->level, geoOptions->bbox[0], geoOptions->bbox[1],
                                  geoOptions->bbox[2], geoOptions->bbox[3], geoOptions->indices[0], geoOptions->indices[1], geoOptions->indices[2], geoOptions->indices[3]);
  if (debug) {
    CDBDebug("Adding REAL %s", values.c_str());
  }
  fileListPerTable[tablename].push_back(values);
  return 0;
}
int CDBAdapterPostgreSQL::setFileString(const char *tablename, const char *file, const char *dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions) {
  std::string values = CT::printf("('%s','%s','%d','%s','%d','%f','%f','%f','%f','%d','%d','%d','%d')", file, dimvalue, dimindex, filedate, geoOptions->level, geoOptions->bbox[0], geoOptions->bbox[1],
                                  geoOptions->bbox[2], geoOptions->bbox[3], geoOptions->indices[0], geoOptions->indices[1], geoOptions->indices[2], geoOptions->indices[3]);
  if (debug) {
    CDBDebug("Adding STRING %s", values.c_str());
  }
  fileListPerTable[tablename].push_back(values);
  return 0;
}
int CDBAdapterPostgreSQL::setFileTimeStamp(const char *tablename, const char *file, const char *dimvalue, int dimindex, const char *filedate, GeoOptions *geoOptions) {
  std::string values = CT::printf("('%s','%s','%d','%s','%d','%f','%f','%f','%f','%d','%d','%d','%d')", file, dimvalue, dimindex, filedate, geoOptions->level, geoOptions->bbox[0], geoOptions->bbox[1],
                                  geoOptions->bbox[2], geoOptions->bbox[3], geoOptions->indices[0], geoOptions->indices[1], geoOptions->indices[2], geoOptions->indices[3]);
  if (debug) {
    CDBDebug("Adding TIMESTAMP %s", values.c_str());
  }
  fileListPerTable[tablename].push_back(values);
  return 0;
}
int CDBAdapterPostgreSQL::addFilesToDataBase() {
  StopWatch_Measure(">CDBAdapterPostgreSQL::addFilesToDataBase");
  if (debug) {
    CDBDebug("Adding files to database");
  }
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string multiInsert = "";
  for (auto &[tablename, records]: fileListPerTable) {
    if (debug) {
      CDBDebug("Updating table %s with %zu records", tablename.c_str(), (records.size()));
    }
    size_t maxIters = 50;
    if (records.size() > 0) {
      size_t rowNumber = 0;
      do {
        multiInsert = CT::printf("INSERT into %s VALUES ", tablename.c_str());
        for (size_t j = 0; j < maxIters; j++) {
          if (j > 0) multiInsert += ',';
          multiInsert += records[rowNumber];
          rowNumber++;
          if (rowNumber >= records.size()) break;
        }
        int status = dataBaseConnection->query(multiInsert.c_str());
        if (status != 0) {
          CDBError("Query failed [%s]:", dataBaseConnection->getError().c_str());
          throw(__LINE__);
        }
      } while (rowNumber < records.size());
    }
    records.clear();
  }
  if (debug) {
    CDBDebug("clearing arrays");
  }
  fileListPerTable.clear();
  StopWatch_Measure("<CDBAdapterPostgreSQL::addFilesToDataBase");
  return 0;
}

int CDBAdapterPostgreSQL::ensureLayerMetadataTable() {
  if (layerMetadataTableReady) return 0;
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string tableColumns("datasetname varchar (511), layername varchar (511), metadatakey varchar (255), updatetime TIMESTAMPTZ, blob JSONB, PRIMARY KEY (datasetname, layername, metadatakey)");

  int status = dataBaseConnection->checkTable("layermetadata", tableColumns.c_str());
  if (status == 1) {
    CDBError("\nFAIL: Table layermetadata could not be created: %s", tableColumns.c_str());
    throw(__LINE__);
  }
  layerMetadataTableReady = true;
  return 0;
}

int CDBAdapterPostgreSQL::storeLayerMetadataBatch(const char *datasetName, const char *layerName, const std::map<std::string, std::string> &metadata) {
  if (metadata.empty()) return 0;
  StopWatch_Measure(">CDBAdapterPostgreSQL::storeLayerMetadataBatch");
  int status = ensureLayerMetadataTable();
  if (status != 0) return status;
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();

  const auto escapedDatasetName = dataBaseConnection->escapeString(datasetName);
  const auto escapedLayerName = dataBaseConnection->escapeString(layerName);
  const auto updateTime = dataBaseConnection->escapeString(CTime::currentDateTime());
  std::string query = "INSERT INTO layermetadata (datasetname, layername, metadatakey, updatetime, blob) VALUES ";
  bool first = true;
  for (const auto &[metadata_key, metadata_blob]: metadata) {
    if (!first) query += ',';
    first = false;
    CT::printfconcat(query, "('%s','%s','%s','%s','%s')", escapedDatasetName.c_str(), escapedLayerName.c_str(), dataBaseConnection->escapeString(metadata_key).c_str(), updateTime.c_str(),
                     dataBaseConnection->escapeString(metadata_blob).c_str());
  }
  query += " ON CONFLICT (datasetname, layername, metadatakey) DO UPDATE SET blob = excluded.blob, updatetime = excluded.updatetime;";

  status = dataBaseConnection->query(query.c_str());
  if (status != 0) {
    CDBError("Unable to insert records: \"%s\", error %s", query.c_str(), dataBaseConnection->getError().c_str());
    throw(__LINE__);
  }
  StopWatch_Measure("<CDBAdapterPostgreSQL::storeLayerMetadataBatch");
  return 0;
}

CDBStore::Store *CDBAdapterPostgreSQL::getLayerMetadataStore(const char *datasetName) {
  StopWatch_Measure(">CDBAdapterPostgreSQL::getLayerMetadata");

  if (this->layerMetaDataStore == nullptr) {
    if (debug) {
      CDBDebug("Need to query layer metadata for %s", datasetName);
    }
    CPGSQLDB *dataBaseConnection = getDataBaseConnection();
    if (dataBaseConnection == NULL) {
      return nullptr;
    }

    std::string query;
    if (datasetName != nullptr) {
      if (checkForValidTokens(datasetName, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-:/.") == false) {
        CDBError("Invalid dataset name. ");
        throw(__LINE__);
      }
      query = CT::printf("SELECT datasetname, layername, metadatakey, blob FROM layermetadata WHERE datasetname = '%s';", datasetName);
    } else {
      query = CT::printf("SELECT datasetname, layername, metadatakey, blob FROM layermetadata");
    }

    this->layerMetaDataStore = dataBaseConnection->queryToStore(query.c_str());
    if (layerMetaDataStore == nullptr) {
      if (debug) {
        CDBDebug("Unable query: \"%s\"", query.c_str());
      }
      return nullptr;
    }
  }

  StopWatch_Measure("<CDBAdapterPostgreSQL::getLayerMetadata");
  return layerMetaDataStore;
}

int CDBAdapterPostgreSQL::dropLayerFromLayerMetadataStore(const char *datasetName, const char *layerName) {
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return -1;
  }

  std::string query = CT::printf("DELETE FROM layermetadata "
                                 "WHERE datasetname='%s' AND layername = '%s';",
                                 datasetName, layerName);
  return dataBaseConnection->query(query.c_str());
}

bool CDBAdapterPostgreSQL::tryAdvisoryLock(size_t key) {
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return false;
  }
  std::string query = CT::printf("SELECT pg_try_advisory_lock(%zu) as \"result\";", key);
  auto *store = dataBaseConnection->queryToStore(query.c_str());
  if (store == nullptr || store->records.size() != 1) {
    CDBError("Query failed [%s]:", dataBaseConnection->getError().c_str());
    return false;
  }
  bool succesfullylocked = store->records[0].get("result") == "t";
  if (succesfullylocked) {
    CDBDebug("pg_try_advisory_lock succesfully locked");
  } else {
    CDBDebug("pg_try_advisory_lock NOT succesfully locked");
  }
  delete store;
  return succesfullylocked;
}

bool CDBAdapterPostgreSQL::advisoryUnLock(size_t key) {
  CPGSQLDB *dataBaseConnection = getDataBaseConnection();
  if (dataBaseConnection == NULL) {
    return false;
  }
  std::string query = CT::printf("SELECT pg_advisory_unlock(%zu) as \"result\";", key);
  auto store = dataBaseConnection->queryToStore(query.c_str());
  if (store == nullptr || store->records.size() != 1) {
    CDBError("Query failed [%s]:", dataBaseConnection->getError().c_str());
    return false;
  }
  bool succesfullyunlocked = store->records[0].get("result") == "t";
  if (succesfullyunlocked) {
    CDBDebug("pg_advisory_unlock succesfully unlocked");
  } else {
    CDBWarning("pg_advisory_unlock NOT succesfully unlocked");
  }
  delete store;
  return succesfullyunlocked;
}

f8box CDBAdapterPostgreSQL::getExtent(CDataSource *dataSource) {
  auto tableName = getTableNameForPathFilterAndDimension(dataSource);
  std::string query = CT::printf("select min(minx) as minx, min(miny) as miny, max(maxx) as maxx, max(maxy) as maxy from %s;", tableName.c_str());
  auto store = dataBaseConnection->queryToStore(query.c_str());
  if (store == NULL || store->records.size() == 0) {
    CDBDebug("Unable to getExtent: No results from db");
    throw __LINE__;
  }
  auto &record = store->records[0];
  return {.left = std::stod(record.get("minx")), .bottom = std::stod(record.get("miny")), .right = std::stod(record.get("maxx")), .top = std::stod(record.get("maxy"))};
}
