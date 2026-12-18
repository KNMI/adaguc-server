
#include "CDebugger.h"
#include "CCDFNetCDFIO.h"
#include "CCDFHDF5IO.h"
#include "CCDFGeoJSONIO.h"
#include "CCDFCSVReader.h"
#include "CCDFPNGIO.h"
#include "CCDFKerchunkIO.h"

#ifndef ADAGUCUTILS_H
#define ADAGUCUTILS_H

CDFReader *findReaderByFileName(std::string fileName);

std::string getStandardName(const CDF::Variable &variable);

#endif