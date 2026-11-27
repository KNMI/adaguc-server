#include "CNetCDFDataWriter.h"
#include "Definitions.h"
#include "CStopWatch.h"
#include "CDataSource.h"
#include "CDrawImage.h"
#include "CDebugger.h"
#include "CGenericDataWarper.h"

#include "CRequest.h"
#include "utils/serverutils.h"
#include <memory>
#include "GenericDataWarper/gdwFindPixelExtent.h"
#include "CCDFObject.h"
#include "CImageWarper.h"
#include "CServerConfig_CPPXSD.h"
#include "CServerParams.h"
#include "CTString.h"
#include "CXMLParser.h"
#include "Types/CPointTypes.h"
#include "Types/GeoParameters.h"
#include "CCDFNetCDFIO.h"
#include "CTime.h"
#include <algorithm>
#include "utils/projectionUtils.h"
#include "utils/sourceExtentToRead.h"
#include <vector>

static const bool CNetCDFDataWriter_DEBUG = false;

void CNetCDFDataWriter::createProjectionVariables(CDFObject *cdfObject, int width, int height, double *bbox) {
  bool isProjected = true;
  if (projectionDimX != NULL) {
    CDBWarning("createProjectionVariables already done");
    return;
  }
  projectionDimX = new CDF::Dimension();
  cdfObject->addDimension(projectionDimX);
  if (isProjected) {
    projectionDimX->name = "x";
  } else {
    projectionDimX->name = "lon";
  }
  projectionDimX->setSize(width);

  projectionVarX = new CDF::Variable();
  cdfObject->addVariable(projectionVarX);
  projectionVarX->setType(CDF_DOUBLE);
  projectionVarX->name = (projectionDimX->name.c_str());
  projectionVarX->isDimension = true;
  projectionVarX->dimensionlinks.push_back(projectionDimX);
  projectionVarX->allocateData(width);

  projectionDimY = new CDF::Dimension();
  cdfObject->addDimension(projectionDimY);
  if (isProjected) {
    projectionDimY->name = "y";
  } else {
    projectionDimY->name = "lat";
  }
  projectionDimY->setSize(height);

  projectionVarY = new CDF::Variable();
  cdfObject->addVariable(projectionVarY);
  projectionVarY->setType(CDF_DOUBLE);
  projectionVarY->name = (projectionDimY->name.c_str());
  projectionVarY->isDimension = true;
  projectionVarY->dimensionlinks.push_back(projectionDimY);

  projectionVarY->allocateData(height);

  if (isProjected) {
    projectionVarX->setAttributeText("standard_name", "projection_x_coordinate");
    projectionVarY->setAttributeText("standard_name", "projection_y_coordinate");
  } else {
    projectionVarX->setAttributeText("standard_name", "longitude");
    projectionVarX->setAttributeText("units", "degrees");
    projectionVarY->setAttributeText("standard_name", "latitude");
    projectionVarY->setAttributeText("units", "degrees");
  }

  double cellSizeX = (bbox[2] - bbox[0]) / (double(width));
  double cellSizeY = (bbox[1] - bbox[3]) / (double(height));

  for (int x = 0; x < width; x++) {
    ((double *)projectionVarX->data)[x] = bbox[0] + double(x) * cellSizeX + cellSizeX / 2;
  }
  for (int y = 0; y < height; y++) {
    ((double *)projectionVarY->data)[y] = bbox[3] + double(y) * cellSizeY + cellSizeY / 2;
  }
}

// Adds the dimensions of a data source, other than x and y, to the file: time, levels and so on, with the values that the request
// asks for. A request can have more than one coverage, each with its own dimensions: the pressure and the temperature of a model
// can have their levels in dimensions with other names. Dimensions that the file already has are used as they are.
int CNetCDFDataWriter::addDimensionsOf(CDataSource *dataSource) {
  if (dataSource->getNumDataObjects() == 0 || dataSource->getDataObject(0)->cdfObject == nullptr) {
    CDBError("The header of %s is not opened", dataSource->layerName.c_str());
    return 1;
  }
  CDFObject *srcObj = dataSource->getDataObject(0)->cdfObject;
  // Create other NonGeo dimensions
  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("Number of requireddims=%lu", dataSource->requiredDims.size());
  }
  for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {

    std::string dimName = "null";

    dimName = dataSource->requiredDims[d].netCDFDimName;
    if (dimName == "none") {
      break;
    }

    if (destCDFObject->getDimensionNE(dimName.c_str()) != nullptr) {
      // Another coverage of this request has this dimension too. Both use it, when they have the same values in it.
      if (valuesOfDimension[dimName] != dataSource->requiredDims[d].uniqueValues) {
        CDBError("The coverages of this request have other values for the dimension [%s]: they cannot be in the same file", dimName.c_str());
        return 1;
      }
      continue;
    }
    valuesOfDimension[dimName] = dataSource->requiredDims[d].uniqueValues;

    CDF::Variable *sourceVar = srcObj->getVariableNE(dimName.c_str());
    if (sourceVar == NULL) {
      CDBWarning("Unable to find dimension [%s], making fake", dimName.c_str());
      auto sourceDim = srcObj->getDimensionNE(dimName.c_str());
      if (sourceDim == NULL) {
        CDBWarning("Unable to find dimension [%s], cannot add anything.", dimName.c_str());
      }
      if (sourceDim != NULL) {
        sourceVar = new CDF::Variable(dimName.c_str(), CDF_INT, {sourceDim}, false);
        sourceVar->allocateData(sourceDim->length);
        srcObj->addVariable(sourceVar);
        sourceVar->setAttributeText("units", "index");
        sourceVar->setAttributeText("long_name", dimName.c_str());
        sourceVar->setAttributeText("standard_name", (dimName + "_index").c_str());
        sourceVar->setAttributeText("comment", "Created by Adaguc, needed to be CF compliant");
        // Fill data with a index
        for (size_t j = 0; j < sourceDim->length; j++) {
          ((int *)sourceVar->data)[j] = j;
        }
      }
    }

    CDataReader::DimensionType dtype = CDataReader::getDimensionType(srcObj, dimName.c_str());
    if (dtype == CDataReader::dtype_none) {
      CDBWarning("dtype_none for %s", dataSource->cfgLayer->Dimension[d].attr.name.c_str());
    }

    bool isTimeDim = dtype == CDataReader::dtype_time || dtype == CDataReader::dtype_reference_time;

    CDF::Dimension *dim = new CDF::Dimension();
    destCDFObject->addDimension(dim);
    dim->name = dimName;

    CDF::Variable *destinationVar = new CDF::Variable();
    destCDFObject->addVariable(destinationVar);
    if (isTimeDim) {
      destinationVar->setType(CDF_DOUBLE);
    } else {
      destinationVar->setType(sourceVar->getType());
    }
    destinationVar->name = (dim->name.c_str());
    destinationVar->isDimension = true;
    destinationVar->dimensionlinks.push_back(dim);

    for (size_t i = 0; i < sourceVar->attributes.size(); i++) {
      destinationVar->setAttribute(sourceVar->attributes[i]->name.c_str(), sourceVar->attributes[i]->getType(), sourceVar->attributes[i]->data, sourceVar->attributes[i]->length);
    }

    dim->setSize(dataSource->requiredDims[d].uniqueValues.size());
    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Adding dimension [%s] with type [%d] and length [%lu]", dimName.c_str(), destinationVar->getType(), dim->length);
    }
    if (dim->length == 0) {
      CDBError("Cannot create dimension [%s] with length zero", dimName.c_str());
      return 1;
    }

    destinationVar->allocateData(dim->length);

    if (CDF::fill(destinationVar->data, destinationVar->getType(), 0, destinationVar->getSize()) != 0) {
      CDBError("Unable to initialize data field to nodata value");
      return 1;
    }

    // Fill dimension with correct data
    for (size_t j = 0; j < dataSource->requiredDims[d].uniqueValues.size(); j++) {
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("START");
      }
      std::string dimValue = dataSource->requiredDims[d].uniqueValues[j].c_str();
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("Setting dimension %s value = %s", dimName.c_str(), dimValue.c_str());
      }
      if (destinationVar->getType() == CDF_STRING) {
        if (CNetCDFDataWriter_DEBUG) {
          CDBDebug("Dimension [%s]: writing string value %s to index %lu", dimName.c_str(), dimValue.c_str(), j);
        }
        ((char **)destinationVar->data)[j] = strdup(dimValue.c_str());
      }
      if (destinationVar->getType() != CDF_STRING) {
        if (isTimeDim) {
          CTime *ctime = CTime::GetCTimeInstance(CDataReader::getTimeDimension(dataSource));
          if (ctime == nullptr) {
            CDBDebug(CTIME_GETINSTANCE_ERROR_MESSAGE);
            return 1;
          }
          double offset = ctime->dateToOffset(ctime->freeDateStringToDate(dimValue.c_str()));
          if (CNetCDFDataWriter_DEBUG) {
            CDBDebug("Dimension [%s]: writing value %s with offset %f to index %lu", dimName.c_str(), dimValue.c_str(), offset, j);
          }
          double *dimData = ((double *)destinationVar->data);
          dimData[j] = offset;
        } else {
          if (CNetCDFDataWriter_DEBUG) {
            CDBDebug("Dimension [%s]: writing scalar value %s to index %lu for variable %s", dimName.c_str(), dimValue.c_str(), j, destinationVar->name.c_str());
          }
          switch (destinationVar->getType()) {
          case CDF_CHAR:
            ((char *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_BYTE:
            ((char *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_UBYTE:
            ((unsigned char *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_SHORT:
            ((short *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_USHORT:
            ((unsigned short *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_INT:
            ((int *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_UINT:
            ((unsigned int *)destinationVar->data)[j] = atoi(dimValue.c_str());
            break;
          case CDF_INT64:
            ((long *)destinationVar->data)[j] = atol(dimValue.c_str());
            break;
          case CDF_UINT64: // TODO: All unsigned versions don't work if the full unsigned range is needed
            ((unsigned long *)destinationVar->data)[j] = atol(dimValue.c_str());
            break;
          case CDF_FLOAT:
            ((float *)destinationVar->data)[j] = atof(dimValue.c_str());
            break;
          case CDF_DOUBLE:
            ((double *)destinationVar->data)[j] = CT::toDouble(dimValue);
            break;
          default:
            CDBError("Unknown var type [%d] for dimension [%s]", destinationVar->getType(), dimName.c_str());
            return 1;
          }
        }
      }

      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("DONE");
      }
    }
  }
  return 0;
}

int CNetCDFDataWriter::init(CServerParams *srvParam, CDataSource *dataSource, int) {

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug(">CNetCDFDataWriter::init");
  }

  // WCS_GoNative defaults to -1 and must have been set to 0 or 1 by the request handling, otherwise the destination grid is undefined.
  if (srvParam->WCS_GoNative != 0 && srvParam->WCS_GoNative != 1) {
    CDBError("WCS_GoNative is not set (value %d), cannot determine the destination grid", srvParam->WCS_GoNative);
    return 1;
  }

  // The destination CDF object structure will be based on the baseDataSource. After that, more variables will be added.
  if (baseDataSource == nullptr) {
    baseDataSource = dataSource;
    destCDFObject = new CDFObject();

    this->srvParam = srvParam;

    std::string randomString = CT::randomString(32);
    tempFileName = CT::printf("%s/%s.nc", srvParam->cfg->TempDir[0].attr.value.c_str(), randomString.c_str());
    CDataReader reader;
    reader.silent = this->silent;
    reader.enableReporting(false);

    int status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER);
    if (status != 0) {
      CDBError("Could not open file: %s", dataSource->getFileName().c_str());
      return 1;
    }

    // Copy global attributes
    CDFObject *srcObj = dataSource->getDataObject(0)->cdfObject;
    for (size_t j = 0; j < srcObj->attributes.size(); j++) {
      destCDFObject->setAttribute(srcObj->attributes[j]->name.c_str(), srcObj->attributes[j]->type, srcObj->attributes[j]->data, srcObj->attributes[j]->length);
    }

    double dfDstBBOX[4];
    double dfSrcBBOX[4];
    // Setup projection
    //  Set up geo parameters. WCS_GoNative is checked to be 0 or 1 at the start of init, so exactly one of the two branches below sets dfDstBBOX.
    const bool goNative = srvParam->WCS_GoNative == 1;
    if (goNative) {
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("GO NATIVE");
      }
      // Native!
      for (int j = 0; j < 4; j++) dfSrcBBOX[j] = dataSource->dfBBOX[j];
      dfDstBBOX[0] = dfSrcBBOX[0];
      dfDstBBOX[1] = dfSrcBBOX[1];
      dfDstBBOX[2] = dfSrcBBOX[2];
      dfDstBBOX[3] = dfSrcBBOX[3];
      srvParam->geoParams.bbox = dfSrcBBOX;
      srvParam->geoParams.width = dataSource->dWidth;
      srvParam->geoParams.height = dataSource->dHeight;
      srvParam->geoParams.crs = dataSource->nativeProj4;

      if (srvParam->Format.length() == 0) srvParam->Format = ("adagucnetcdf");
    }

    std::string srvParamBboxProj4Params = CImageWarper::getProj4FromId(dataSource, srvParam->responceCrs);
    std::string srvParamGridProj4Params = CImageWarper::getProj4FromId(dataSource, srvParam->geoParams.crs);
    GeoParameters serverWCSGeoParams = this->srvParam->geoParams;
    if (!srvParamBboxProj4Params.empty()) {
      serverWCSGeoParams.crs = srvParamBboxProj4Params;
    }
    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Found srvParamBboxProj4Params [%s]", srvParamBboxProj4Params.c_str());
      CDBDebug("Found srvParamGridProj4Params [%s]", srvParamGridProj4Params.c_str());
    }

    if (!goNative) {
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("GO NON NATIVE");
      }

      // Non native projection units
      for (int j = 0; j < 4; j++) dfSrcBBOX[j] = dataSource->dfBBOX[j];
      srvParam->geoParams.bbox.toArray(dfDstBBOX);

      /* BBOX_CRS is set, that means that we have to recalculate the BBOX and the RESX/RESY from the BBOX_CRS coordinate to the CRS coordinates */
      if (srvParam->responceCrs.empty() == false && srvParam->responceCrs != srvParam->geoParams.crs) {
        CDBDebug("BBOX_CRS is set, that means that we have to recalculate the BBOX and the RESX/RESY from the BBOX_CRS coordinate to the CRS coordinates ");

        CImageWarper warper;

        status = warper.initreproj(srvParamGridProj4Params.c_str(), serverWCSGeoParams, &srvParam->cfg->Projection);
        if (status != 0) {
          CDBError("Unable to initialize projection");
          return 1;
        }
        double dfBBOX[4];
        srvParam->geoParams.bbox.toArray(dfBBOX);

        CDBDebug("(%f, %f) (%d, %d) %f %f %f %f", srvParam->dfResX, srvParam->dfResY, srvParam->geoParams.width, srvParam->geoParams.height, dfBBOX[0], dfBBOX[1], dfBBOX[2], dfBBOX[3]);

        warper.reprojBBOX(dfBBOX);
        srvParam->geoParams.bbox = dfBBOX;
        serverWCSGeoParams.bbox = dfBBOX;
        for (int j = 0; j < 4; j++) {
          dfDstBBOX[j] = dfBBOX[j];
        }

        /* If resolution is set, recalculate it */
        if (srvParam->dfResX != 0 && srvParam->dfResY != 0) {
          double resXInRequestedCRS = fabs((dfBBOX[2] - dfBBOX[0]) / srvParam->geoParams.width);
          double resYInRequestedCRS = fabs((dfBBOX[3] - dfBBOX[1]) / srvParam->geoParams.height);
          srvParam->dfResX = resXInRequestedCRS;
          srvParam->dfResY = resYInRequestedCRS;
        }

        CDBDebug("(%f, %f) (%d, %d) %f %f %f %f", srvParam->dfResX, srvParam->dfResY, srvParam->geoParams.width, srvParam->geoParams.height, dfBBOX[0], dfBBOX[1], dfBBOX[2], dfBBOX[3]);
      }

      /* CRS is provided, but not RESX+RESY or HEIGHT+WIDTH, calculate here */
      if (srvParam->dfResX == 0 && srvParam->dfResY == 0 && !srvParam->dFound_WidthOrHeight) {
        CDBDebug("CRS is provided, but not RESX+RESY or HEIGHT+WIDTH, calculate it");
        CImageWarper warper;
        dataSource->srvParams = this->srvParam;
        status = warper.initreproj(dataSource, serverWCSGeoParams, &srvParam->cfg->Projection);
        if (status != 0) {
          CDBError("Unable to initialize projection");
          return 1;
        }
        double dfBBOX[4];
        for (int j = 0; j < 4; j++) dfBBOX[j] = dataSource->dfBBOX[j];
        warper.findExtent(dataSource, dfBBOX);
        double resXInRequestedCRS = fabs((dfBBOX[2] - dfBBOX[0]) / dataSource->dWidth);
        double resYInRequestedCRS = fabs((dfBBOX[3] - dfBBOX[1]) / dataSource->dHeight);
        srvParam->dfResX = resXInRequestedCRS;
        srvParam->dfResY = resYInRequestedCRS;
        CDBDebug("(%f, %f) (%d, %d) %f %f %f %f", srvParam->dfResX, srvParam->dfResY, srvParam->geoParams.width, srvParam->geoParams.height, dfBBOX[0], dfBBOX[1], dfBBOX[2], dfBBOX[3]);
      }

      // dfResX and dfResY are in the CRS ore ResponseCRS
      if (srvParam->dfResX != 0 && srvParam->dfResY != 0) {
        srvParam->geoParams.width = int(fabs(((dfDstBBOX[2] - dfDstBBOX[0]) / srvParam->dfResX)) + 0.5);
        srvParam->geoParams.height = int(fabs(((dfDstBBOX[1] - dfDstBBOX[3]) / srvParam->dfResY)) + 0.5);
      }
    }
    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("(%f, %f) (%d, %d) %f %f %f %f", srvParam->dfResX, srvParam->dfResY, srvParam->geoParams.width, srvParam->geoParams.height, dfDstBBOX[0], dfDstBBOX[1], dfDstBBOX[2], dfDstBBOX[3]);
    }

    if (srvParam->geoParams.width > 20000 || srvParam->geoParams.height > 20000) {
      CDBError("Requested Width or Height is larger than 20000 pixels. Aborting request.");
      return 1;
    }

    // Adjust history
    std::string historyText = "";
    CDF::Attribute *historyAttr = destCDFObject->getAttributeNE("history");
    if (historyAttr != NULL) {
      historyText = historyAttr->toString();
    }

    std::string adagucwcsdestgrid;
    double rx = fabs((dfDstBBOX[2] - dfDstBBOX[0]) / srvParam->geoParams.width);
    double ry = fabs((dfDstBBOX[3] - dfDstBBOX[1]) / srvParam->geoParams.height);
    adagucwcsdestgrid = CT::printf("width=%d&height=%d&resx=%f&resy=%f&bbox=%f,%f,%f,%f&crs=%s", srvParam->geoParams.width, srvParam->geoParams.height, rx, ry, dfDstBBOX[0], dfDstBBOX[1],
                                   dfDstBBOX[2], dfDstBBOX[3], CT::trim(srvParam->geoParams.crs).c_str());

    std::string newHistoryText = CT::printf("Created by ADAGUC WCS Server version %s, destination grid settings: %s. %s", ADAGUCSERVER_VERSION, adagucwcsdestgrid.c_str(), historyText.c_str());
    destCDFObject->setAttributeText("history", newHistoryText.c_str());

    // Write dest grid attribute
    destCDFObject->setAttributeText("adaguc_wcs_destgridspec", adagucwcsdestgrid.c_str());

    // Write CF Convertion variable
    destCDFObject->setAttributeText("Conventions", "CF-1.6");

    // Create projection variables
    createProjectionVariables(destCDFObject, srvParam->geoParams.width, srvParam->geoParams.height, dfDstBBOX);

    // Move uuid
    CDF::Attribute *uuid = destCDFObject->getAttributeNE("uuid");
    if (uuid != NULL) {
      uuid->name = "input_uuid";
    }

    CDF::Attribute *tracking_id = destCDFObject->getAttributeNE("tracking_id");
    if (tracking_id != NULL) {
      tracking_id->name = "invar_tracking_id";
    }

    // Now it will work also on gridded polygondata
    destCDFObject->removeAttribute("featureType");

    // Remove attributes which have no meaning anymore
    destCDFObject->removeAttribute("geospatial_increment");
    destCDFObject->removeAttribute("geospatial_lat_max");
    destCDFObject->removeAttribute("geospatial_lat_min");
    destCDFObject->removeAttribute("geospatial_lon_max ");

    destCDFObject->removeAttribute("geospatial_lon_min");
    destCDFObject->removeAttribute("domain");
    std::string software = CT::printf("ADAGUC WCS Server version %s", ADAGUCSERVER_VERSION);
    destCDFObject->setAttributeText("software", software.c_str());
    destCDFObject->removeAttribute("software_platform");
    destCDFObject->removeAttribute("time_coverage_end");
    destCDFObject->removeAttribute("time_coverage_start");
    destCDFObject->removeAttribute("time_number_gaps");
    destCDFObject->removeAttribute("time_number_steps");

    destCDFObject->addVariable(new CDF::Variable("crs", CDF_CHAR));

    // The dimensions of the first coverage; those of the others follow below
  }

  // Another coverage of the same request: its header is not opened yet
  if (dataSource != baseDataSource) {
    for (size_t j = 0; j < dataSource->getNumDataObjects(); j++) {
      if (dataSource->getDataObject(j)->cdfVariable != nullptr) continue;
      CDataReader reader;
      reader.silent = this->silent;
      if (reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER) != 0) {
        CDBError("Could not open file: %s", dataSource->getFileName().c_str());
        return 1;
      }
      reader.close();
      break;
    }
  }
  if (addDimensionsOf(dataSource) != 0) return 1;

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("CREATE VARIABLES");
  }
  // Create variables

  for (size_t j = 0; j < dataSource->getNumDataObjects(); j++) {
    if (dataSource->getDataObject(j)->cdfVariable == nullptr) {
      CDBError("The variable [%s] of %s is not found", dObjgetVariableName(*dataSource->getDataObject(j)).c_str(), dataSource->layerName.c_str());
      return 1;
    }
    // Two coverages of the same variable, like the wind speed in two units, would be one variable in the file
    if (destCDFObject->getVariableNE(dataSource->getDataObject(j)->cdfVariable->name.c_str()) != nullptr) {
      CDBError("The variable [%s] is in more than one coverage of this request: they cannot be in the same file", dataSource->getDataObject(j)->cdfVariable->name.c_str());
      return 1;
    }
    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("INIT START %lu/%lu for %s", j, dataSource->getNumDataObjects(), dataSource->getDataObject(j)->variableName.c_str());
    }
    CDF::Variable *destVar = new CDF::Variable();
    destCDFObject->addVariable(destVar);
    CDF::Variable *sourceVar = dataSource->getDataObject(j)->cdfVariable;
    destVar->name = (sourceVar->name.c_str());

    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Name = %s, type = %d", sourceVar->name.c_str(), sourceVar->getType());
    }

    destVar->setType(sourceVar->getType());
    size_t varSize = 1;
    for (size_t i = 0; i < sourceVar->dimensionlinks.size(); i++) {
      // The last two dimensions are y and x, in that order: that is how addData writes every step, also when the source file
      // stores x before y (dataSource->swapXYDimensions) or names them differently, like lat and lon.
      CDF::Dimension *d = NULL;
      if (i == (sourceVar->dimensionlinks.size() - 1) - 0) {
        d = projectionDimX;
      } else if (i == (sourceVar->dimensionlinks.size() - 1) - 1) {
        d = projectionDimY;
      } else {
        d = destCDFObject->getDimensionNE(sourceVar->dimensionlinks[i]->name.c_str());
      }
      if (d == NULL) {
        CDBError("Unable to add dimension nr %lu, name[%s]", i, sourceVar->dimensionlinks[i]->name.c_str());
        std::string r;
        for (auto &dim: destCDFObject->dimensionlinks) {
          r += dim->name.c_str();
          r += " ";
        }
        CDBDebug("Available dimensions: [%s]\nModel:\n%s ", r.c_str(), CDF::dump(destCDFObject).c_str());
        throw(__LINE__);
      }
      destVar->dimensionlinks.push_back(d);

      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("Using dimension %s with size %lu", d->name.c_str(), d->getSize());
      }

      varSize *= d->getSize();
    }

    // addData places the data of every step in the order of the required dimensions (see dataStepIndex), the first one outermost.
    // The variable must have its dimensions in that same order, whatever their order in the source file: otherwise the values of a
    // request for more than one time step and more than one level are at the wrong time and level. The last two are y and x.
    if (destVar->dimensionlinks.size() > 2) {
      auto placeInRequiredDims = [dataSource](const CDF::Dimension *dimension) {
        for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {
          if (dataSource->requiredDims[d].netCDFDimName == dimension->name) return (int)d;
        }
        return -1;
      };
      std::stable_sort(destVar->dimensionlinks.begin(), destVar->dimensionlinks.end() - 2,
                       [&placeInRequiredDims](const CDF::Dimension *a, const CDF::Dimension *b) { return placeInRequiredDims(a) < placeInRequiredDims(b); });
    }

    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Allocating %lu elements for variable %s", varSize / (projectionDimX->getSize() * projectionDimY->getSize()), destVar->name.c_str());
    }

    // A request can limit the number of cells of the coverage (MAXCELLS), counted over all time steps, levels and other dimension
    // values. Checked here, before any data is read. The EDR service reads the numbers of this message: keep its wording.
    if (srvParam->wcsMaxCells > 0 && varSize > srvParam->wcsMaxCells) {
      size_t cellsPerStep = projectionDimX->getSize() * projectionDimY->getSize();
      CDBError("The coverage of [%s] has %lu cells (%lu x %lu cells for %lu time steps, levels or other dimension values), which is more than the maximum of %lu cells",
               destVar->name.c_str(), varSize, projectionDimX->getSize(), projectionDimY->getSize(), cellsPerStep > 0 ? varSize / cellsPerStep : 0, srvParam->wcsMaxCells);
      return 1;
    }

    if (CDF::allocateData(destVar->getType(), &destVar->data, varSize) != 0) {
      CDBError("Unable to allocate data for variable %s with %lu elements", destVar->name.c_str(), varSize);
      return 1;
    }
    double dfNoData = NAN;
    if (dataSource->getDataObject(j)->hasNodataValue == 1) {
      dfNoData = dataSource->getDataObject(j)->dfNodataValue;
      // Only the header is read here. CDataReader unpacks the nodata value (scale_factor and add_offset) when it reads the data,
      // and that value becomes the _FillValue, so fill with it too: otherwise cells without data do not match the _FillValue.
      CDF::Attribute *scaleFactor = sourceVar->getAttributeNE("scale_factor");
      if (scaleFactor != nullptr && !sourceVar->fillValueIsUnpacked) {
        double dfScaleFactor = 1, dfAddOffset = 0;
        scaleFactor->getData(&dfScaleFactor, 1);
        CDF::Attribute *addOffset = sourceVar->getAttributeNE("add_offset");
        if (addOffset != nullptr) addOffset->getData(&dfAddOffset, 1);
        if (destVar->getType() == CDF_FLOAT) {
          dfNoData = (float)dfNoData * (float)dfScaleFactor + (float)dfAddOffset;
        } else {
          dfNoData = dfNoData * dfScaleFactor + dfAddOffset;
        }
      }
    }

    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Filling variable data of size %lu", varSize);
    }

    if (CDF::fill(destVar->data, destVar->getType(), dfNoData, varSize) != 0) {
      CDBError("Unable to initialize data field to nodata value");
      return 1;
    }

    if (CNetCDFDataWriter_DEBUG) {
      CDBDebug("Setting attributes");
    }
    for (size_t i = 0; i < sourceVar->attributes.size(); i++) {
      if (sourceVar->attributes[i]->name != "scale_factor" && sourceVar->attributes[i]->name != "add_offset" && sourceVar->attributes[i]->name != "_FillValue") {
        destVar->setAttribute(sourceVar->attributes[i]->name.c_str(), sourceVar->attributes[i]->getType(), sourceVar->attributes[i]->data, sourceVar->attributes[i]->length);
      }
    }

    destVar->setAttributeText("grid_mapping", "crs");
  }

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("DONE");
  }

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("<CNetCDFDataWriter::init");
  }

  return 0;
}

int CNetCDFDataWriter::addData(std::vector<CDataSource *> &dataSources) {
  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("Add data");
  }
  int status;
  bool verbose = false;
  // The projection grid of the warper only depends on the source and destination grid, so data sources with the same source grid (like levels) share it.
  std::unique_ptr<GenericDataWarper> genericDataWarper;
  GeoParameters genericDataWarperSourceGeo;
  for (size_t i = 0; i < dataSources.size(); i++) {
    CDataSource *dataSource = dataSources[i];
    CDataReader reader;
    reader.silent = this->silent;
    reader.enableReporting(verbose);
    //     render

    if (verbose) {
      CDBDebug("Reading file %s", dataSource->getFileName().c_str());
    }
    // A step in the same file as the previous one, like the next level, has the same grid and needs the same part of it. That part
    // is read at once: opening the header first, to find the part again, takes most of the time of a request for a few cells of
    // many levels.
    auto previousStep = extentOfPreviousStep.find(dataSource);
    const bool samePartAsPreviousStep = previousStep != extentOfPreviousStep.end() && previousStep->second.fileName == dataSource->getFileName();
    if (!samePartAsPreviousStep) {
      status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_HEADER);
    }

    CImageWarper warper;
    dataSource->srvParams = this->srvParam;

    std::string srvParamGridProj4Params = CImageWarper::getProj4FromId(dataSource, srvParam->geoParams.crs);
    GeoParameters clonedSrvGeoParams;
    clonedSrvGeoParams = srvParam->geoParams;
    clonedSrvGeoParams.crs = srvParamGridProj4Params;

    status = warper.initreproj(dataSource, clonedSrvGeoParams, &srvParam->cfg->Projection);
    if (status != 0) {
      CDBError("Unable to initialize projection");
      return 1;
    }
    GeoParameters sourceGeo;

    // Where the world repeats in the destination grid, see getWorldShifts
    std::vector<double> worldShifts = getWorldShifts(srvParamGridProj4Params, srvParam->geoParams.bbox, warper);
    bool usePixelExtent = false;
    bool readsSourceExtent = false; // Only a part of the source grid is read, see findSourceExtentToRead
    AxesOfExtent axesOfExtent;
    bool optimizeExtentForTiles = false;
    if (dataSource->cfgLayer->TileSettings.size() == 1 && !dataSource->cfgLayer->TileSettings[0].attr.optimizeextent.empty()) {
      if (dataSource->cfgLayer->TileSettings[0].attr.optimizeextent == "true") {
        optimizeExtentForTiles = true;
      }
    }

    // Not for a grid that is put in the order of -180 to 180 after it is read: see findSourceExtentToRead
    if (optimizeExtentForTiles && dataSource->useLonTransformation == -1) {
      usePixelExtent = true;
    }

    if (usePixelExtent) {
      sourceGeo.width = dataSource->dWidth;
      sourceGeo.height = dataSource->dHeight;
      sourceGeo.bbox = dataSource->dfBBOX;
      sourceGeo.cellsizeX = dataSource->dfCellSizeX;
      sourceGeo.cellsizeY = dataSource->dfCellSizeY;
      sourceGeo.crs = dataSource->nativeProj4;

      int PXExtentBasedOnSource[4];
      PXExtentBasedOnSource[0] = 0;
      PXExtentBasedOnSource[1] = 0;
      PXExtentBasedOnSource[2] = dataSource->dWidth;
      ;
      PXExtentBasedOnSource[3] = dataSource->dHeight;
      ;
      gdwFindPixelExtent(PXExtentBasedOnSource, sourceGeo, this->srvParam->geoParams, &warper);

      if (PXExtentBasedOnSource[0] == PXExtentBasedOnSource[2] || PXExtentBasedOnSource[1] == PXExtentBasedOnSource[3]) {
        return 1;
      }

      if (verbose) {
        CDBDebug("Opening extent [%d, %d, %d, %d]", PXExtentBasedOnSource[0], PXExtentBasedOnSource[1], PXExtentBasedOnSource[2], PXExtentBasedOnSource[3]);
      }
      axesOfExtent.dataSource = dataSource;
      status = reader.openExtent(dataSource, CNETCDFREADER_MODE_OPEN_EXTENT, PXExtentBasedOnSource);

      /* Check if there is any data in the found grid. The statistics are of this part of the grid only, so they are not kept in the
         data source: that also holds them for the whole grid, and copies of a data source, as tile creation makes, share its pointer. */
      Statistics extentStatistics;
      extentStatistics.calculate(dataSource);
      if (verbose) {
        CDBDebug("min %f, max %f samples %lu", extentStatistics.min, extentStatistics.max, extentStatistics.getNumSamples());
      }
      if (extentStatistics.getNumSamples() == 0) return 1;
    } else {
      int sourceExtent[4];
      if (samePartAsPreviousStep) {
        std::copy(previousStep->second.extent, previousStep->second.extent + 4, sourceExtent);
        readsSourceExtent = true;
      } else {
        readsSourceExtent = findSourceExtentToRead(dataSource, this->srvParam->geoParams, &warper, !worldShifts.empty(), 0, sourceExtent);
      }
      if (verbose) {
        CDBDebug("Reading datafield%s", readsSourceExtent ? " for the extent that is needed" : "");
      }
      if (readsSourceExtent) {
        ExtentOfFile &extentOfFile = extentOfPreviousStep[dataSource];
        extentOfFile.fileName = dataSource->getFileName();
        std::copy(sourceExtent, sourceExtent + 4, extentOfFile.extent);
        axesOfExtent.dataSource = dataSource;
        status = reader.openExtent(dataSource, CNETCDFREADER_MODE_OPEN_EXTENT, sourceExtent);
      } else {
        status = reader.open(dataSource, CNETCDFREADER_MODE_OPEN_ALL);
      }
    }
    sourceGeo.width = dataSource->dWidth;
    sourceGeo.height = dataSource->dHeight;
    sourceGeo.bbox = dataSource->dfBBOX;
    sourceGeo.cellsizeX = dataSource->dfCellSizeX;
    sourceGeo.cellsizeY = dataSource->dfCellSizeY;
    sourceGeo.crs = dataSource->nativeProj4;

    if (status != 0) {
      CDBError("Could not open file: %s", dataSource->getFileName().c_str());
      return 1;
    }

    for (size_t j = 0; j < dataSource->getNumDataObjects(); j++) {
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("START %lu/%lu with variable [%s]", j, baseDataSource->getNumDataObjects(), dataSource->getDataObject(j)->cdfVariable->name.c_str());
      }

      CDF::Variable *variable = destCDFObject->getVariableThrows(dataSource->getDataObject(j)->cdfVariable->name.c_str());
      ;

      // Set dimension
      CCDFDims *dims = dataSource->getCDFDims();
      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("Setting nrof dimensions %lu", dims->size());
      }
      if (dims->size() == 0) {
        CDBDebug("Note: This datasource [%lu] has no dimensions", i);
      }

      /*
       * This step figures out the required dimindex for each dimension based on timestep.
       */
      std::vector<int> dimIndices(dims->size() + 1);

      if (verbose) {
        CDBDebug("Looping dims [%lu]", dataSource->requiredDims.size());
      }
      for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {
        dimIndices[d] = 0;
        std::string dimName = dataSource->requiredDims[d].netCDFDimName;
        if (verbose) {
          CDBDebug("Looping dim [%s]", dimName.c_str());
        }
        if (dimName == "none") {
          break;
        }
        CDataReader::DimensionType dtype = CDataReader::getDimensionType(dataSource->getDataObject(j)->cdfObject, dimName.c_str());
        if (dtype == CDataReader::dtype_none) {
          CDBWarning("dtype_none for %s", dataSource->cfgLayer->Dimension[d].attr.name.c_str());
        }

        bool isTimeDim = false;
        if (dtype == CDataReader::dtype_time || dtype == CDataReader::dtype_reference_time) {
          isTimeDim = true;
        }
        std::string dimValue = dataSource->getDimensionValueForNameAndStep(dimName.c_str(), dataSource->getCurrentTimeStep());
        int indexTofind = -1;

        if (verbose) {
          CDBDebug("dimName.c_str() %s dimValue  = %s  step %d", dimName.c_str(), dimValue.c_str(), dataSource->getCurrentTimeStep());
        }

        CDF::Variable *var = destCDFObject->getVariableThrows(dimName.c_str());
        if (var->getType() == CDF_STRING) {
          for (size_t j = 0; j < var->getSize(); j++) {
            if (dimValue == ((char **)var->data)[j]) {
              indexTofind = j;
              break;
            }
          }
        }

        if (var->getType() != CDF_STRING) {
          if (isTimeDim) {
            CTime *ctime = CTime::GetCTimeInstance(CDataReader::getTimeDimension(dataSource));
            if (ctime == nullptr) {
              CDBDebug(CTIME_GETINSTANCE_ERROR_MESSAGE);
              return 1;
            }

            double offset = ctime->dateToOffset(ctime->freeDateStringToDate(dimValue.c_str()));
            for (size_t j = 0; j < var->getSize(); j++) {
              if (((double *)var->data)[j] == offset) {
                indexTofind = j;
                break;
              }
            }
          } else {
            double valueToFind = CT::toDouble(dimValue);
            for (size_t j = 0; j < var->getSize(); j++) {
              double value;
              switch (var->getType()) {
              case CDF_CHAR:
                value = ((char *)var->data)[j];
                break;
              case CDF_BYTE:
                value = ((char *)var->data)[j];
                break;
              case CDF_UBYTE:
                value = ((unsigned char *)var->data)[j];
                break;
              case CDF_SHORT:
                value = ((short *)var->data)[j];
                break;
              case CDF_USHORT:
                value = ((unsigned short *)var->data)[j];
                break;
              case CDF_INT:
                value = ((int *)var->data)[j];
                break;
              case CDF_UINT:
                value = ((unsigned int *)var->data)[j];
                break;
              case CDF_INT64: // TODO: This is a narrowing conversion, as not all long's can be exactly represented in a double
                value = ((long *)var->data)[j];
                break;
              case CDF_UINT64: // TODO: This is a narrowing conversion, as not all long's can be exactly represented in a double
                value = ((unsigned long *)var->data)[j];
                break;
              case CDF_FLOAT:
                value = ((float *)var->data)[j];
                break;
              case CDF_DOUBLE:
                value = ((double *)var->data)[j];
                break;
              default:
                CDBError("Unknown var type [%d] for dimension [%s]", var->getType(), dimName.c_str());
                return 1;
              }
              if (value == valueToFind) {
                indexTofind = j;
                break;
              }
            }
          }
        }
        if (indexTofind == -1) {
          CDBError("Unable to find dim value %s in destination object", dimValue.c_str());
          return 1;
        }
        if (CNetCDFDataWriter_DEBUG) {
          CDBDebug("Found dimindex %d for dimvalue %s", indexTofind, dimValue.c_str());
        }
        dimIndices[d] = indexTofind;
      }

      int _dimMultiplier = 1;

      std::vector<int> dimMultipliers(dims->size() + 1);
      for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {
        dimMultipliers[(dataSource->requiredDims.size() - 1) - d] = _dimMultiplier;
        _dimMultiplier *= dataSource->requiredDims[(dataSource->requiredDims.size() - 1) - d].uniqueValues.size();
      }

      if (CNetCDFDataWriter_DEBUG) {
        for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {
          CDBDebug("For [%s]: index = %d, multiplier = %d", dataSource->requiredDims[d].name.c_str(), dimIndices[d], dimMultipliers[d]);
        }
      }

      int dataStepIndex = 0;
      for (size_t d = 0; d < dataSource->requiredDims.size(); d++) {
        dataStepIndex += dimMultipliers[d] * dimIndices[d];
      }

      if (CNetCDFDataWriter_DEBUG) {
        CDBDebug("DataStep index = %d, timestep = %d", dataStepIndex, dataSource->getCurrentTimeStep());
      }

      std::string dataSourceProjectionString = CT::trim(warper.getDestProjString());
      destCDFObject->getVariableThrows("crs")->setAttributeText("proj4_params", dataSourceProjectionString.c_str());

      /* Lookup possible projection EPSG codes based on this */
      std::vector<CServerConfig::XMLE_Projection> *prj = &dataSource->srvParams->cfg->Projection;
      destCDFObject->getVariableThrows("crs")->setAttributeText("id", "unknown");
      for (size_t j = 0; j < (*prj).size(); j++) {
        if (CT::trim((*prj)[j].attr.proj4) == dataSourceProjectionString) {
          destCDFObject->getVariableThrows("crs")->setAttributeText("id", (*prj)[j].attr.id);
          break;
        }
      }

      void *sourceData = dataSource->getDataObject(j)->cdfVariable->data;

      Settings settings;
      settings.width = srvParam->geoParams.width;
      settings.height = srvParam->geoParams.height;

      settings.rField = NULL;
      settings.gField = NULL;
      settings.bField = NULL;
      settings.numField = NULL;
      settings.trueColorRGBA = (drawFunctionMode == CNetCDFDataWriter_AVG_RGB);

      if (settings.trueColorRGBA) {
        size_t size = settings.width * settings.height;

        settings.rField = new float[size];
        settings.gField = new float[size];
        settings.bField = new float[size];
        settings.numField = new int[size];
        for (size_t j = 0; j < size; j++) {
          settings.rField[j] = 0;
          settings.gField[j] = 0;
          settings.bField[j] = 0;
          settings.numField[j] = 0;
        }
      }

      size_t elementOffset = dataStepIndex * settings.width * settings.height;
      if (verbose) {
        CDBDebug("elementOffset = %lu", elementOffset);
      }
      void *warpedData = NULL;
      switch (variable->getType()) {
      case CDF_CHAR:
        warpedData = ((char *)variable->data) + elementOffset;
        break;
      case CDF_BYTE:
        warpedData = ((char *)variable->data) + elementOffset;
        break;
      case CDF_UBYTE:
        warpedData = ((unsigned char *)variable->data) + elementOffset;
        break;
      case CDF_SHORT:
        warpedData = ((short *)variable->data) + elementOffset;
        break;
      case CDF_USHORT:
        warpedData = ((unsigned short *)variable->data) + elementOffset;
        break;
      case CDF_INT:
        warpedData = ((int *)variable->data) + elementOffset;
        break;
      case CDF_UINT:
        warpedData = ((unsigned int *)variable->data) + elementOffset;
        break;
      case CDF_INT64:
        warpedData = ((long *)variable->data) + elementOffset;
        break;
      case CDF_UINT64:
        warpedData = ((unsigned long *)variable->data) + elementOffset;
        break;
      case CDF_FLOAT:
        warpedData = ((float *)variable->data) + elementOffset;
        break;
      case CDF_DOUBLE:
        warpedData = ((double *)variable->data) + elementOffset;
        break;
      default:
        CDBError("Unknown var type [%d]", variable->getType());
        return 1;
      }

      settings.data = warpedData;

      if (verbose) {
        CDBDebug("Warping from %dx%d to %lux%lu", sourceGeo.width, sourceGeo.height, settings.width, settings.height);
      }

      if (!genericDataWarper || !(genericDataWarperSourceGeo == sourceGeo)) {
        genericDataWarper = std::make_unique<GenericDataWarper>();
        genericDataWarperSourceGeo = sourceGeo;
      }

      if (drawFunctionMode == CNetCDFDataWriter_NEAREST) {
        GDWArgs args = {.warper = &warper, .sourceData = sourceData, .sourceGeoParams = sourceGeo, .destGeoParams = srvParam->geoParams};
        auto dataType = variable->getType();
        auto renderNearest = [&settings, dataType](GenericDataWarper &dataWarper, GDWArgs &renderArgs) {
#define RENDER(CDFTYPE, CPPTYPE)                                                                                                                                                                       \
  if (dataType == CDFTYPE)                                                                                                                                                                             \
    dataWarper.render<CPPTYPE>(renderArgs, [&settings](int x, int y, CPPTYPE val, GDWState &warperState) { return drawFunction_nearest<CPPTYPE>(x, y, val, warperState, settings); });
          ENUMERATE_OVER_CDFTYPES(RENDER)
#undef RENDER
        };
        renderNearest(*genericDataWarper, args);

        // Beyond 180 degrees east or west the world repeats: draw the source grid there too, with the destination grid shifted by
        // the width of the world. Each shift has its own warper: the projection grid that a warper keeps is that of one destination grid.
        for (double shift : worldShifts) {
          GDWArgs shiftedArgs = args;
          shiftedArgs.destGeoParams.bbox.left += shift;
          shiftedArgs.destGeoParams.bbox.right += shift;
          GenericDataWarper shiftedDataWarper;
          renderNearest(shiftedDataWarper, shiftedArgs);
        }
      }

      if (drawFunctionMode == CNetCDFDataWriter_AVG_RGB) {
        GDWArgs args = {.warper = &warper, .sourceData = sourceData, .sourceGeoParams = sourceGeo, .destGeoParams = srvParam->geoParams};
        auto dataType = variable->getType();

#define RENDER(CDFTYPE, CPPTYPE)                                                                                                                                                                       \
  if (dataType == CDFTYPE)                                                                                                                                                                             \
    genericDataWarper->render<CPPTYPE>(args, [&settings](int x, int y, CPPTYPE val, GDWState &warperState) { return drawFunction_avg_rgb<CPPTYPE>(x, y, val, warperState, settings); });
        ENUMERATE_OVER_CDFTYPES(RENDER)
#undef RENDER
      }

      reader.close();

      if (settings.trueColorRGBA) {
        delete[] settings.rField;
        delete[] settings.gField;
        delete[] settings.bField;
        delete[] settings.numField;
        settings.rField = NULL;
        settings.gField = NULL;
        settings.bField = NULL;
        settings.numField = NULL;
      }
      // Set _FillValue
      if (dataSource->getDataObject(j)->hasNodataValue) {
        if (variable->getAttributeNE("_FillValue") == NULL) {
          variable->setAttribute("_FillValue", variable->getType(), dataSource->getDataObject(j)->dfNodataValue);
        }
      }

      // Copy feature paramlist
      if (dataSource->getDataObject(j)->features.empty() == false) {
        std::string paramListAttr = "";
        std::string featureVarName = variable->name.c_str();
        std::string featureDimIndexName = featureVarName + "_index";
        CDBDebug("featureDimIndexName = %s", featureDimIndexName.c_str());
        CDF::Dimension *featureIndexDim = destCDFObject->getDimensionNE(featureDimIndexName.c_str());
        CDF::Variable *featureIndexVar = NULL;
        if (featureIndexDim == NULL) {
          featureIndexDim = new CDF::Dimension();
          featureIndexDim->setSize(dataSource->getDataObject(j)->features.size());
          featureIndexDim->name = featureDimIndexName.c_str();
          ;
          destCDFObject->addDimension(featureIndexDim);
          featureIndexVar = new CDF::Variable();
          featureIndexVar->name = featureDimIndexName.c_str();
          featureIndexVar->setType(CDF_UINT);
          featureIndexVar->setAttributeText("long_name", "feature index number");
          featureIndexVar->setAttributeText("auxiliary", variable->name.c_str());
          featureIndexVar->dimensionlinks.push_back(featureIndexDim);
          featureIndexVar->allocateData(featureIndexDim->getSize());
          destCDFObject->addVariable(featureIndexVar);
        }
        featureIndexVar = destCDFObject->getVariableThrows(featureDimIndexName.c_str());
        int featureIndex = 0;
        std::map<int, CFeature>::iterator featureIt;
        for (featureIt = dataSource->getDataObject(j)->features.begin(); featureIt != dataSource->getDataObject(j)->features.end(); ++featureIt) {
          CFeature *feature = &featureIt->second;
          if (featureIndex != featureIt->first) {
            CDBError("featureIndex!=featureIt->first: [%d,%d]", featureIndex, featureIt->first);
            return 1;
          }
          if (feature->paramMap.empty() == false) {
            std::map<std::string, std::string>::iterator paramItemIt;
            for (paramItemIt = feature->paramMap.begin(); paramItemIt != feature->paramMap.end(); ++paramItemIt) {
              std::string newfeatureVarName = variable->name.c_str();
              CT::printfconcat(newfeatureVarName, "_%s", paramItemIt->first.c_str());
              CDF::Variable *featureVar = destCDFObject->getVariableNE(newfeatureVarName.c_str());
              if (featureVar == NULL) {
                if (paramListAttr.length() > 0) {
                  paramListAttr += ",";
                }
                paramListAttr += newfeatureVarName;
                featureVar = new CDF::Variable();
                featureVar->name = newfeatureVarName.c_str();
                featureVar->setType(CDF_STRING);
                featureVar->dimensionlinks.push_back(featureIndexDim);
                featureVar->allocateData(dataSource->getDataObject(j)->features.size());
                destCDFObject->addVariable(featureVar);
                featureVar->setAttributeText("long_name", paramItemIt->first.c_str());
                featureVar->setAttributeText("auxiliary", variable->name.c_str());
              }
              char *str = strdup(paramItemIt->second.c_str());
              ((char **)featureVar->data)[featureIndex] = str;
            }
          }
          ((int *)featureIndexVar->data)[featureIndex] = featureIndex;
          featureIndex++;
        }
        variable->setAttributeText("paramlist", paramListAttr.c_str());
      }
    }
  }

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("Add data done");
  }

  return 0;
}

int CNetCDFDataWriter::writeFile(const char *fileName, int adaguctilelevel, bool enableCompression) {
  if (adaguctilelevel != -1) {
    destCDFObject->setAttribute("adaguctilelevel", CDF_INT, &adaguctilelevel, 1);
  }
  CDFNetCDFWriter *netCDFWriter = new CDFNetCDFWriter(destCDFObject);
  netCDFWriter->setNetCDFMode(4);
  if (enableCompression) {
    netCDFWriter->setDeflateShuffle(1, 2, 0);
  }
  int status = netCDFWriter->write(fileName);
  delete netCDFWriter;

  if (status != 0) {
    CDBError("Unable to write file to temporary directory");
    return 1;
  }
  return 0;
}

int CNetCDFDataWriter::end() {

  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("CNetCDFDataWriter::end()");
  }

  const char *pszADAGUCWriteToFile = getenv("ADAGUC_WRITETOFILE");
  if (pszADAGUCWriteToFile != NULL) {
    CDFNetCDFWriter *netCDFWriter = new CDFNetCDFWriter(destCDFObject);
    netCDFWriter->setNetCDFMode(4);
    CDBDebug("Write to ADAGUC_WRITETOFILE %s", pszADAGUCWriteToFile);
    int status = netCDFWriter->write(pszADAGUCWriteToFile);
    if (status != 0) {
      CDBError("Unable to write file to file specified in ADAGUC_WRITETOFILE");
      return 1;
    }
    delete netCDFWriter;
    return 0;
  }
  CDFNetCDFWriter *netCDFWriter = new CDFNetCDFWriter(destCDFObject);

  if (CT::equalsIgnoreCase(srvParam->Format, "NetCDF3")) {
    // NetCDF-3 (classic) has no 64-bit integer type, so a variable of that type can't be
    // written as classic output at all. Report this clearly up front instead of letting it
    // fail deep inside the netCDF library with a cryptic, generic NC_EBADTYPE message.
    for (CDF::Variable *variable: destCDFObject->variables) {
      if (variable->currentType == CDF_INT64 || variable->currentType == CDF_UINT64) {
        CDBError("Unable to write NetCDF3 (classic) output: variable '%s' is a 64-bit integer, which NetCDF3 does not support. Use FORMAT=NetCDF4 instead.", variable->name.c_str());
        delete netCDFWriter;
        return 1;
      }
    }
    netCDFWriter->setNetCDFMode(3);
  } else {
    netCDFWriter->setNetCDFMode(4);
    netCDFWriter->setDeflateShuffle(1, 2, 0);
  }

  int status = netCDFWriter->write(tempFileName.c_str());

  delete netCDFWriter;

  if (status != 0) {
    CDBError("Unable to write file to temporary directory");
    return 1;
  }

  std::string humanReadableString = srvParam->Format;
  humanReadableString += "_";
  humanReadableString += dObjgetVariableName(*baseDataSource->getDataObject(0));
  for (size_t i = 0; i < baseDataSource->requiredDims.size(); i++) {
    CT::printfconcat(humanReadableString, "_%s", baseDataSource->requiredDims[i].value.c_str());
  }
  CT::replaceSelf(humanReadableString, ":", "_");
  CT::replaceSelf(humanReadableString, ".", "_");
  humanReadableString += ".nc";

  int returnCode = 0;
  FILE *fp = fopen(tempFileName.c_str(), "r");
  if (fp == NULL) {
    CDBError("Invalid File: %s<br>\n", tempFileName.c_str());
    returnCode = 1;
  } else {
    // Send the binary data
    fseek(fp, 0L, SEEK_END);
    size_t endPos = ftell(fp);
    fseek(fp, 0L, SEEK_SET);

    CDBDebug("Now start streaming %lu bytes to the client", endPos);
    printf("Content-Disposition: attachment; filename=%s\r\n", humanReadableString.c_str());
    printf("Content-Description: File Transfer\r\n");
    printf("Content-Transfer-Encoding: binary\r\n");
    printf("Content-Length: %zu\r\n", endPos);
    printf("%s%s\r\n\n", "Content-Type:application/netcdf", srvParam->getResponseHeaders(srvParam->getCacheControlOption()).c_str());
    copyFileToStream(fp, stdout);
    fclose(fp);
    fclose(stdout);
  }
  // Remove temporary file
  remove(tempFileName.c_str());
  CDBDebug("Done");
  if (returnCode != 0) return 1;
  return status;
}

CNetCDFDataWriter::CNetCDFDataWriter() {
  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("CNetCDFDataWriter::CNetCDFDataWriter()");
  }

  destCDFObject = NULL;
  baseDataSource = NULL;
  projectionDimX = NULL;
  projectionDimY = NULL;
  projectionVarX = NULL;
  projectionVarY = NULL;
  drawFunctionMode = CNetCDFDataWriter_NEAREST;
}
CNetCDFDataWriter::~CNetCDFDataWriter() {
  if (CNetCDFDataWriter_DEBUG) {
    CDBDebug("CNetCDFDataWriter::~CNetCDFDataWriter()");
  }
  delete destCDFObject;
  destCDFObject = NULL;
}

void CNetCDFDataWriter::setInterpolationMode(int mode) { drawFunctionMode = mode; }
