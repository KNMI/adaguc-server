#include "CAutoResource.h"
#include "CDebugger.h"
#include "CTString.h"
#include "CServerError.h"
#include "CDFObjectStore.h"
#include "kerchunk/KerchunkReferences.h"
#include "CReporter.h"
#include "CServerParams.h"
#include "CStopWatch.h"
#include <sys/stat.h>

int CAutoResource::configure(CServerParams *srvParam, bool plain) {
  int status;
  // Dataset configuration is done in CREQUEST BEFORE INCLUDES are parsed
  status = configureAutoResource(srvParam, plain);
  if (status != 0) return status;
  return 0;
};

int CAutoResource::configureDataset(CServerParams *srvParam, bool) {

  if (srvParam == NULL || srvParam->cfg == NULL) {
    CDBDebug("configureDataset: srvParam->cfg == NULL");
    return 1;
  }

  // Configure the server based an an available dataset
  if (srvParam->datasetLocation.empty() == false) {
    // datasetLocation is usually an inspire dataset unique identifier

    // Check if dataset extension is enabled
    bool datasetEnabled = false;

    for (size_t j = 0; j < srvParam->cfg->Dataset.size(); j++) {

      if (srvParam->cfg->Dataset[j].attr.enabled == "true" && srvParam->cfg->Dataset[j].attr.location.empty() == false) {

        datasetEnabled = true;
        break;
      }
    }

    if (datasetEnabled == false) {
      CDBError("Dataset is not enabled for this service. ");
      return 1;
    }

    if (checkForValidTokens(srvParam->datasetLocation, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-:/.") == false) {
      CDBError("Invalid dataset name. ");
      return 1;
    }
    std::string internalDatasetLocation = srvParam->datasetLocation;

    CT::replaceSelf(internalDatasetLocation, ":", "_");
    CT::replaceSelf(internalDatasetLocation, "/", "_");

    std::string datasetConfigFile = "";
    for (size_t j = 0; j < srvParam->cfg->Dataset.size(); j++) {
      std::string testDataSet = srvParam->cfg->Dataset[j].attr.location;

      CT::printfconcat(testDataSet, "/%s.xml", internalDatasetLocation.c_str());

      // Check whether this config file exists.
      struct stat stFileInfo;
      if (stat(testDataSet.c_str(), &stFileInfo) != 0) {
        continue;
      } else {
        datasetConfigFile = testDataSet;
        break;
      }
    }

    if (datasetConfigFile.length() == 0) {
      setExceptionType(ServiceExceptionType::InvalidDataset);
      CDBError("No such dataset");
      return 1;
    }

    if (srvParam->verbose) {
      CDBDebug("Found dataset %s", datasetConfigFile.c_str());
    }

    // Add the dataset file to the current configuration
    int status = srvParam->parseConfigFile(datasetConfigFile);
    if (status != 0) {
      CDBError("Invalid dataset configuration file.");
      return 1;
    }

    // Set server title based on dataset
    std::string serverTitle = "";
    if (serverTitle.empty() && srvParam->datasetLocation.empty() == false) {
      serverTitle = CT::basename(srvParam->datasetLocation);
    }
    setServerTitle(srvParam, serverTitle);

    // Adjust online resource in order to pass on dataset parameters
    std::string onlineResource = srvParam->getOnlineResource();
    std::string stringToAdd;
    stringToAdd += "DATASET=";
    stringToAdd += srvParam->datasetLocation;
    stringToAdd += "&amp;";
    onlineResource += stringToAdd;
    srvParam->setOnlineResource(onlineResource);

    // Disable autoResourceLocation
    srvParam->autoResourceLocation = "";

    // DONE check if dataset has valid tokens [OK]
    // DONE check if sub config file exists for this identifier [OK]
    // DONE load config file and add it to existing object. [OK]
    // DONE Adjust online resource: provide dataset [OK]
    // DONE Adjust unique cache file identifier for each dataset. [OK]
    // DONE Disable autoResourceLocation [OK]
    // Done Escape identifier, : and / tokens to _
    // DONE check if WMS INSPIRE global metadata URL can be the same for all services (NO) [OK]
  }
  return 0;
};

int CAutoResource::setServerTitle(CServerParams *srvParam, std::string serverTitle) {
  if (serverTitle.length() > 0) {
    // Replace invalid XML tokens with valid ones
    CT::replaceSelf(serverTitle, "@", " at ");
    CT::replaceSelf(serverTitle, "<", "[");
    CT::replaceSelf(serverTitle, ">", "]");
    CT::replaceSelf(serverTitle, "&", "&amp;");
    if (srvParam->cfg->WMS.size() > 0) {
      if (srvParam->cfg->WMS[0].Title.size() > 0) {
        std::string title = "";
        title += serverTitle;
        srvParam->cfg->WMS[0].Title[0].elementValue = title;
      }
      if (srvParam->cfg->WMS[0].RootLayer.size() > 0) {
        if (srvParam->cfg->WMS[0].RootLayer[0].Title.size() > 0) {
          std::string title = "WMS of  ";
          title += serverTitle;
          srvParam->cfg->WMS[0].RootLayer[0].Title[0].elementValue = title;
        }
      }
    }
    if (srvParam->cfg->WCS.size() > 0) {
      if (srvParam->cfg->WCS[0].Title.size() > 0) {
        std::string title = "ADAGUC_AUTO_WCS_";
        title += serverTitle;
        srvParam->cfg->WCS[0].Title[0].elementValue = title;
      }
    }
  }
  return 0;
}

/* The directories that automatic resources are read from, without symbolic links and ending in a slash */
static std::vector<std::string> getAutoResourceDirectories(CServerParams *srvParam) {
  std::vector<std::string> directories;
  if (srvParam->cfg->AutoResource.empty()) return directories;
  for (const auto &dir: srvParam->cfg->AutoResource[0].Dir) {
    char baseDir[PATH_MAX];
    // Like CServerParams::checkResolvePath: a directory without prefix is not used
    if (dir.attr.prefix.empty() || realpath(dir.attr.basedir.c_str(), baseDir) == NULL || strlen(baseDir) == 0) continue;
    std::string directory = baseDir;
    if (directory.back() != '/') directory += '/';
    directories.push_back(directory);
  }
  return directories;
}

/**
 * Whether a file that a kerchunk reference file points to may be read for an automatic resource: only a file on disk that is,
 * after following symbolic links, in one of the directories of automatic resources. Returns the problem, empty when it may.
 * The problem is the same for a file that is somewhere else and for a file that is not there, so that it cannot be used to
 * find out which files the server has.
 */
static std::string checkReferencedFile(const Kerchunk::ReferencedFile &file, const std::vector<std::string> &directories) {
  if (file.url.empty() || file.url[0] != '/' || !file.s3Region.empty()) {
    return "the reference file of an automatic resource can only point to files on disk";
  }
  char resolvedPath[PATH_MAX];
  if (realpath(file.url.c_str(), resolvedPath) != NULL) {
    for (const auto &directory: directories) {
      if (CT::startsWith(resolvedPath, directory)) return "";
    }
  }
  return "the reference file of an automatic resource can only point to files in the directories of automatic resources, and such a file is not there";
}

int CAutoResource::configureAutoResource(CServerParams *srvParam, bool plain) {
  // Configure the server automatically based on a local file resource (given via the KVP key source=<value>).
  // This method does nothing if srvParam->autoResourceLocation is empty.
  if (srvParam->autoResourceLocation.empty() == false) {
    srvParam->internalAutoResourceLocation = srvParam->autoResourceLocation;

    if (srvParam->isAutoResourceEnabled() == false) {
      CDBError("Automatic resource is not enabled");
      return 1;
    }

    // Remote OpenDAP/HTTP(S) resources are intentionally not supported here (removed: SSRF risk).
    // Only local files, jailed to the configured <AutoResource><Dir> entries, are allowed.
    bool isValidResource = false;
    if (srvParam->isAutoLocalFileResourceEnabled()) {
      if (checkIfPathHasValidTokens(srvParam->autoResourceLocation) == false) {
        CDBError("Invalid token(s), unable to read file %s", srvParam->autoResourceLocation.c_str());
        return 1;
      }
      if (CT::startsWith(srvParam->autoResourceLocation, "http://") || CT::startsWith(srvParam->autoResourceLocation, "https://") ||
          CT::startsWith(srvParam->autoResourceLocation, "dods://") || CT::startsWith(srvParam->autoResourceLocation, "dodsc://") ||
          CT::startsWith(srvParam->autoResourceLocation, "ncdods://")) {
        CDBError("Remote resources are not supported, only local files");
        return 1;
      }
      if (srvParam->checkResolvePath(srvParam->autoResourceLocation, srvParam->internalAutoResourceLocation) == false) {
        CDBDebug("Unable to resolve path for autoresource file %s", srvParam->autoResourceLocation.c_str());
        CDBDebug("Please note that only absolute paths without symbolic links can be used");
        return 1;
      }
      // A kerchunk reference file says where its data is read from: as automatic resource only from these directories
      Kerchunk::setReferencedFileCheck([directories = getAutoResourceDirectories(srvParam)](const Kerchunk::ReferencedFile &file) { return checkReferencedFile(file, directories); });
      isValidResource = true;
    }

    if (isValidResource == false) {
      CDBError("Invalid resource location");
      readyHandleError();
      return 1;
    }

    // Generate the list of OpenDAP variables automatically based on the variables available in the OpenDAP dataset
    if (srvParam->autoResourceVariable.empty() || srvParam->autoResourceVariable == "*") {
      // Try to retrieve a list of variables from the OpenDAPURL.
      srvParam->autoResourceVariable = ("");
      // Open the opendap resource
      CDBDebug("OGC REQUEST Remote resource %s", srvParam->internalAutoResourceLocation.c_str());
      CDFObject *cdfObject = NULL;
      if (plain == false) {
        cdfObject = CDFObjectStore::getCDFObjectStore()->getCDFObjectHeader(NULL, srvParam, srvParam->internalAutoResourceLocation.c_str());
      } else {
        cdfObject = CDFObjectStore::getCDFObjectStore()->getCDFObjectHeaderPlain(NULL, srvParam, srvParam->internalAutoResourceLocation.c_str());
      }
      if (cdfObject != NULL) {
        for (size_t j = 0; j < cdfObject->variables.size(); j++) {
          if (cdfObject->variables[j]->dimensionlinks.size() >= 2 || plain == true) {
            if (cdfObject->variables[j]->getAttributeNE("ADAGUC_SKIP") == NULL || plain == true) {
              if (cdfObject->variables[j]->name != "lon" && cdfObject->variables[j]->name != "lat" && cdfObject->variables[j]->name != "lon_bounds" &&
                  cdfObject->variables[j]->name != "lat_bounds" && cdfObject->variables[j]->name != "time_bounds" && cdfObject->variables[j]->name != "lon_bnds" &&
                  cdfObject->variables[j]->name != "lat_bnds" && cdfObject->variables[j]->name != "time_bnds" && cdfObject->variables[j]->name != "time" &&
                  (CT::indexOf(cdfObject->variables[j]->name, "_bnds") == -1)) {
                bool skip = false;
                CDF::Attribute *standard_name = cdfObject->variables[j]->getAttributeNE("standard_name");
                if (standard_name != NULL) {
                  std::string standard_name_value = standard_name->toString();
                  if (standard_name_value == "longitude" || standard_name_value == "latitude" || standard_name_value == "time") {
                    skip = true;
                  }
                }
                if (skip == false) {
                  if (srvParam->autoResourceVariable.length() > 0) srvParam->autoResourceVariable += ",";
                  srvParam->autoResourceVariable += cdfObject->variables[j]->name;
                }
              }
            }
          }
        }
      }
      int status = 0;
      if (srvParam->autoResourceVariable.length() == 0) status = 1;
      if (status != 0) {
        CDBError("Unable to load dataset");
        return 1;
      }
    }

// Generate a generic title for this OpenDAP service, based on the title element in the OPeNDAP header
// Open the opendap resource
    StopWatch_Measure("Opening data file [%s]", srvParam->internalAutoResourceLocation.c_str());
    CDFObject *cdfObject = NULL;
    if (plain == false) {
      cdfObject = CDFObjectStore::getCDFObjectStore()->getCDFObjectHeader(NULL, srvParam, srvParam->internalAutoResourceLocation.c_str());
    } else {
      cdfObject = CDFObjectStore::getCDFObjectStore()->getCDFObjectHeaderPlain(NULL, srvParam, srvParam->internalAutoResourceLocation.c_str());
    }
    if (cdfObject == NULL) {
      CDBError("Unable to open resource %s", srvParam->autoResourceLocation.c_str());
      return 1;
    }
    StopWatch_Measure("File opened");
    std::string serverTitle = "";
    try {
      serverTitle = cdfObject->getAttributeThrows("title")->toString();
    } catch (int e) {
    }

    // If no title is set in the global NetCDF attributes, use the source= value
    if (serverTitle.empty() && srvParam->autoResourceLocation.empty() == false) {
      serverTitle = std::string("AutoResource ") + CT::basename(srvParam->autoResourceLocation);
    }

    setServerTitle(srvParam, serverTitle);

    std::string serverSummary = "";
    std::string serverDescription = "";
    std::string serverSource = "";
    std::string serverReferences = "";
    std::string serverInstitution = "";
    std::string serverHistory = "";
    std::string serverComments = "";
    std::string serverDisclaimer = "";

    try {
      serverSummary = cdfObject->getAttributeThrows("summary")->toString();
    } catch (int e) {
    }
    try {
      serverDescription = cdfObject->getAttributeThrows("description")->toString();
    } catch (int e) {
    }
    try {
      serverSource = cdfObject->getAttributeThrows("source")->toString();
    } catch (int e) {
    }
    try {
      serverReferences = cdfObject->getAttributeThrows("references")->toString();
    } catch (int e) {
    }
    try {
      serverInstitution = cdfObject->getAttributeThrows("institution")->toString();
    } catch (int e) {
    }
    try {
      serverHistory = cdfObject->getAttributeThrows("history")->toString();
    } catch (int e) {
    }
    try {
      serverComments = cdfObject->getAttributeThrows("comments")->toString();
    } catch (int e) {
    }
    try {
      serverDisclaimer = cdfObject->getAttributeThrows("disclaimer")->toString();
    } catch (int e) {
    }

    std::string serverAbstract = "";
    if (serverInstitution.length() > 0) {
      CT::printfconcat(serverAbstract, "Institution: %s.\n", serverInstitution.c_str());
    }
    if (serverSummary.length() > 0) {
      CT::printfconcat(serverAbstract, "Summary: %s.\n", serverSummary.c_str());
    }
    if (serverDescription.length() > 0) {
      CT::printfconcat(serverAbstract, "Description: '%s'.\n", serverDescription.c_str());
    }
    if (serverSource.length() > 0) {
      CT::printfconcat(serverAbstract, "Source: %s.\n", serverSource.c_str());
    }
    if (serverReferences.length() > 0) {
      CT::printfconcat(serverAbstract, "References: %s.\n", serverReferences.c_str());
    }
    if (serverHistory.length() > 0) {
      CT::printfconcat(serverAbstract, "History: %s.\n", serverHistory.c_str());
    }
    if (serverComments.length() > 0) {
      CT::printfconcat(serverAbstract, "Comments: %s.\n", serverComments.c_str());
    }
    if (serverDisclaimer.length() > 0) {
      CT::printfconcat(serverAbstract, "Disclaimer: %s.\n", serverDisclaimer.c_str());
    }

    // Replace invalid XML tokens with valid ones
    CT::replaceSelf(serverAbstract, "@", " at ");
    CT::replaceSelf(serverAbstract, "<", "[");
    CT::replaceSelf(serverAbstract, ">", "]");
    CT::replaceSelf(serverAbstract, "&", "&amp;");

    size_t l = serverAbstract.length();
    for (size_t j = 0; j < l; j++) {
      unsigned char c = (unsigned char)serverAbstract[j];
      if (c < 32 || c > 126) c = '!';
      serverAbstract[j] = c;
    }

    if (serverAbstract.length() > 0) {
      if (srvParam->cfg->WMS.size() > 0) {
        if (srvParam->cfg->WMS[0].Abstract.size() > 0) {
          srvParam->cfg->WMS[0].Abstract[0].elementValue = serverAbstract;
        }
      }
    }

    // Generate layers based on the OpenDAP variables
    std::vector<std::string> variables = CT::split(srvParam->autoResourceVariable, ",");
    for (size_t j = 0; j < variables.size(); j++) {
      std::vector<std::string> variableNames;
      variableNames.push_back(variables[j]);
      addXMLLayerToConfig(srvParam, cdfObject, variableNames, "", srvParam->internalAutoResourceLocation);
    }

    // KNMI HDF5 lightning (LGT) files are read as lightning events, their image grids are added as layers that read the file as grids
    if (plain == false && cdfObject->getVariableNE("discharge1.event_type") != NULL) {
      for (size_t imageNr = 1; cdfObject->getVariableNE(CT::printf("image%zu.image_data", imageNr)) != NULL; imageNr++) {
        addXMLLayerToConfig(srvParam, cdfObject, {CT::printf("image%zu.image_data", imageNr)}, "", srvParam->internalAutoResourceLocation);
        auto &gridLayer = srvParam->cfg->Layer.back();
        gridLayer.RenderMethod.clear(); // Not point data like the events
        CServerConfig::XMLE_DataReader *dataReader = addXmlObj(gridLayer.DataReader);
        dataReader->elementValue = "HDF5";
        dataReader->attr.mode = "grid";
      }
    }

    // Find derived wind parameters
    std::vector<std::string> detectStrings;
    for (size_t v = 0; v < variables.size(); v++) {
      int dirLoc = CT::indexOf(variables[v], "_dir");
      if (dirLoc > 0) {
        detectStrings.push_back(CT::substring(variables[v], 0, dirLoc));
      }
    }

    // Detect  <...>_speed and <...>_dir for ASCAT data
    std::string searchVar;
    for (size_t v = 0; v < detectStrings.size(); v++) {
      searchVar = CT::printf("%s_speed", detectStrings[v].c_str());
      CDF::Variable *varSpeed = cdfObject->getVariableNE(searchVar);
      searchVar = CT::printf("%s_dir", detectStrings[v].c_str());
      CDF::Variable *varDirection = cdfObject->getVariableNE(searchVar);
      if (varSpeed != NULL && varDirection != NULL) {
        std::vector<std::string> variableNames;
        variableNames.push_back(varSpeed->name);
        variableNames.push_back(varDirection->name);
        addXMLLayerToConfig(srvParam, cdfObject, variableNames, "derived", srvParam->internalAutoResourceLocation);
        CREPORT_INFO_NODOC("Found derived wind parameters *_dir and *_speed. Assuming ASCAT data.", CReportMessage::Categories::GENERAL);
      }
    }

    // Detect dd and ff for wind direction and wind speed
    CDF::Variable *varSpeed = cdfObject->getVariableNE("ff");
    CDF::Variable *varDirection = cdfObject->getVariableNE("dd");
    if (varSpeed != NULL && varDirection != NULL) {
      std::vector<std::string> variableNames;
      variableNames.push_back(varSpeed->name);
      variableNames.push_back(varDirection->name);
      addXMLLayerToConfig(srvParam, cdfObject, variableNames, "derived", srvParam->internalAutoResourceLocation);
      CREPORT_INFO_NODOC("Detected ff and dd wind variables.", CReportMessage::Categories::GENERAL);
    }

    // Detect wind vectors based on standardnames
    int varindex_x = -1, varindex_y = -1;
    for (size_t j = 0; j < cdfObject->variables.size(); j++) {
      try {
        std::string standard_name = cdfObject->variables[j]->getAttributeThrows("standard_name")->toString();
        if (standard_name == "eastward_wind" || standard_name == "x_wind") {
          varindex_x = j;
        }
        if (standard_name == "northward_wind" || standard_name == "y_wind") {
          varindex_y = j;
        }
      } catch (int e) {
      }

      if (varindex_x != -1 && varindex_y != -1) {
        std::vector<std::string> variableNames;
        variableNames.push_back(cdfObject->variables[varindex_x]->name);
        variableNames.push_back(cdfObject->variables[varindex_y]->name);
        CREPORT_INFO_NODOC("Detected standard name wind variables.", CReportMessage::Categories::GENERAL);
        addXMLLayerToConfig(srvParam, cdfObject, variableNames, "derived", srvParam->internalAutoResourceLocation);
        varindex_x = -1;
        varindex_y = -1;
      }
    }

    // Adjust online resource in order to pass on variable and source parameters
    std::string onlineResource = srvParam->getOnlineResource();
    std::string stringToAdd;
    stringToAdd += "source=";
    std::string autoResourceLocation = CT::encodeURL(srvParam->autoResourceLocation); // urlencode only the filename
    stringToAdd += autoResourceLocation;

    stringToAdd += "&amp;";
    onlineResource += stringToAdd;
    srvParam->setOnlineResource(onlineResource);

    StopWatch_Measure("Auto opendap configured");
  }
  return 0;
};

void CAutoResource::addXMLLayerToConfig(CServerParams *const srvParam, CDFObject *cdfObject, const std::vector<std::string> &variableNames, const std::string &group, const std::string &location) {
  CServerConfig::XMLE_Layer xmleLayer;
  CServerConfig::XMLE_FilePath *xmleFilePath = addXmlObj(xmleLayer.FilePath);

  xmleLayer.attr.type = ("database");
  xmleFilePath->elementValue = location;
  xmleFilePath->attr.filter = ("");

  if (!group.empty()) {
    CServerConfig::XMLE_Group *xmleGroup = addXmlObj(xmleLayer.Group);
    xmleGroup->attr.value = group;
  }

  for (size_t j = 0; j < variableNames.size(); j++) {
    CServerConfig::XMLE_Variable *xmleVariable = addXmlObj(xmleLayer.Variable);
    xmleVariable->elementValue = variableNames[j];
  }

  if (variableNames.size() > 0) {
    CDF::Variable *variable = cdfObject->getVariableNE(variableNames[0]);
    if (variable != NULL) {
      CDF::Attribute *featureType = cdfObject->getAttributeNE("featureType");
      if (featureType != NULL) {
        // TODO This must be accomplished with standard name / global attribute mappings
        if (featureType->toString() == "timeSeries" || featureType->toString() == "point") {
          CServerConfig::XMLE_RenderMethod xmleRenderMethod;
          xmleRenderMethod.elementValue = ("point");
          xmleLayer.RenderMethod.insert(xmleLayer.RenderMethod.begin(), xmleRenderMethod);
        }
      }
      CDF::Attribute *adaguc_data_type = variable->getAttributeNE("adaguc_data_type");
      if (adaguc_data_type != NULL) {

        if (adaguc_data_type->toString() == "CConvertGeoJSON") {
          CServerConfig::XMLE_RenderMethod xmleRenderMethod;
          CREPORT_INFO_NODOC("adaguc_data_type set to CConvertGeoJSON. Assuming polyline render method for now.", CReportMessage::Categories::GENERAL);
          xmleRenderMethod.elementValue = ("polyline");
          xmleLayer.RenderMethod.insert(xmleLayer.RenderMethod.begin(), xmleRenderMethod);
        }

        if (adaguc_data_type->toString() == "CConvertGeoJSONPOLYGON") {
          CServerConfig::XMLE_RenderMethod xmleRenderMethod;
          CREPORT_INFO_NODOC("adaguc_data_type set to CConvertGeoJSONPOLYGON. Assuming polyline render method for now.", CReportMessage::Categories::GENERAL);
          xmleRenderMethod.elementValue = ("polyline");
          xmleLayer.RenderMethod.insert(xmleLayer.RenderMethod.begin(), xmleRenderMethod);
        }

        if (adaguc_data_type->toString() == "CConvertGeoJSONPOINT") {
          CServerConfig::XMLE_RenderMethod xmleRenderMethod;
          CREPORT_INFO_NODOC("adaguc_data_type set to CConvertGeoJSONPOINT. Assuming point render method for now.", CReportMessage::Categories::GENERAL);
          xmleRenderMethod.elementValue = ("point");
          xmleLayer.RenderMethod.insert(xmleLayer.RenderMethod.begin(), xmleRenderMethod);
        }
      }
    }
  }

  if (variableNames.size() == 1) {
    CDF::Variable *variable = cdfObject->getVariableNE(variableNames[0]);
    if (variable != NULL) {
      CDF::Attribute *attribute = variable->getAttributeNE("standard_name");
      if (attribute != NULL) {
        if (attribute->toString() == "rgba") {
          CServerConfig::XMLE_RenderMethod *xmleRenderMethod = addXmlObj(xmleLayer.RenderMethod);
          CREPORT_INFO_NODOC("Only one variable. Assuming grid and setting render method to rgba. Overriding previously set render method.", CReportMessage::Categories::GENERAL);
          xmleRenderMethod->elementValue = ("rgba");
        }
      }
    }
  }

  if (variableNames.size() == 2) {
    std::string newName = CT::printf("%s + %s", variableNames[0].c_str(), variableNames[1].c_str());

    CServerConfig::XMLE_Title *xmleTitle = addXmlObj(xmleLayer.Title);
    xmleTitle->elementValue = newName;

    CServerConfig::XMLE_Name *xmleName = addXmlObj(xmleLayer.Name);

    CT::replaceSelf(newName, "+", "and");
    CT::replaceSelf(newName, " ", "_");
    newName = CT::encodeURL(newName);
    xmleName->elementValue = newName;
    CServerConfig::XMLE_RenderMethod *xmleRenderMethod = addXmlObj(xmleLayer.RenderMethod);
    CREPORT_INFO_NODOC("Exactly two variables: Assuming wind and setting render method to nearestpoint. Overriding previously set render method.", CReportMessage::Categories::GENERAL);
    xmleRenderMethod->elementValue = ("nearestpoint");
  }

  // Set imagetext property
  if (srvParam->cfg->AutoResource.size() > 0) {
    if (srvParam->cfg->AutoResource[0].ImageText.size() > 0) {
      CServerConfig::XMLE_ImageText *xmleImageText = addXmlObj(xmleLayer.ImageText);
      if (srvParam->cfg->AutoResource[0].ImageText[0].elementValue.empty() == false) {
        xmleImageText->elementValue = srvParam->cfg->AutoResource[0].ImageText[0].elementValue;
      }
      if (srvParam->cfg->AutoResource[0].ImageText[0].attr.attribute.empty() == false) {
        xmleImageText->attr.attribute = srvParam->cfg->AutoResource[0].ImageText[0].attr.attribute;
      }
    }
  }

  // Add the layer to the configuration
  srvParam->cfg->Layer.push_back(std::move(xmleLayer));
};
