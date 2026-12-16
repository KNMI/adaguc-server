/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reads NetCDF3 and NetCDF4 files through kerchunk references, into the ADAGUC common data model
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-14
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

#ifndef CCDFKERCHUNKIO_H
#define CCDFKERCHUNKIO_H

#include "CCDFDataModel.h"
#include "CCDFReader.h"

#include <map>
#include <memory>
#include <string>

namespace Kerchunk {
  struct Array;
  struct References;
} // namespace Kerchunk

/**
 * Reads files, like NetCDF3 and NetCDF4 files, through a kerchunk reference file. The reference file tells which arrays the
 * files have and where their chunks are, see kerchunk/KerchunkReferences.h. The data is read from disk, or with range requests
 * over HTTP(S) or from S3, several chunks at the same time. The NetCDF library is not used.
 *
 * The reference file is read when it is opened; that gives all metadata and usually the coordinates. Reading a variable only
 * reads the chunks that hold the selection.
 */
class CDFKerchunkReader : public CDFReader {
private:
  std::unique_ptr<Kerchunk::References> references;
  std::map<std::string, std::shared_ptr<Kerchunk::Array>> arrays; // By variable name
  bool coordinatesAreFetched = false;

  /**
   * Reads the coordinate variables that are not in the reference file itself, all in one go. A request for a map needs
   * several of them (like x and y); read one by one, each would be a round trip.
   */
  void fetchCoordinates();

public:
  /** True when the location is read with this reader without <DataReader>KERCHUNK</DataReader> in the layer, see Kerchunk::isKerchunkLocation */
  static bool isKerchunkLocation(const std::string &location);

  CDFKerchunkReader();
  ~CDFKerchunkReader();

  int open(const char *fileName) override;
  int close() override;

  int _readVariableData(CDF::Variable *var, CDFType type) override;
  int _readVariableData(CDF::Variable *var, CDFType type, size_t *start, size_t *count, ptrdiff_t *stride) override;
};

#endif
