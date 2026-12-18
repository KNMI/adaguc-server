/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Writes a kerchunk reference file for a NetCDF file
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-18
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

#ifndef KERCHUNKWRITER_H
#define KERCHUNKWRITER_H

#include <cstddef>
#include <string>

/**
 * Writes the kerchunk reference file of a NetCDF3 or NetCDF4 file: the reference file that KerchunkReferences.h reads. It is
 * written like kerchunk writes it (JSON, version 1), so that other readers of kerchunk references can use it too.
 *
 * The NetCDF file can be on disk, on a web server or on S3. It is read through ObjectStore::BufferedFile, in blocks, so only
 * the headers and what goes in the reference file are fetched. The NetCDF library is not used: it cannot read through the
 * range requests and credentials of adaguc. A NetCDF4 file is read with the HDF5 library (dimensions, variables and attributes
 * like the NetCDF library reads them, the position and length of every chunk, and the filters in the order of the file), a
 * NetCDF3 file with an own reader of its header (one chunk per variable, and one chunk per record for record variables). The
 * data itself is not read, except for what goes in the reference file: small variables, strings of any length and compact
 * datasets.
 *
 * Not supported, with the reason as the problem: user-defined types (compound, enum, opaque, variable length), fixed-length
 * texts longer than one character, filters other than deflate, shuffle, fletcher32, zstd and blosc, datasets in external
 * files, virtual datasets and files with a user block.
 */
namespace Kerchunk {

  struct WriterOptions {
    // Where the NetCDF file is read from when the references are used, like https://host/bucket/file.nc, s3://bucket/file.nc
    // or a path. A relative path is relative to the reference file. Empty: where the NetCDF file is now (its absolute path,
    // or its URL).
    std::string location;
    // A variable of which the chunks together are smaller than this many bytes is put in the reference file itself. 0: none
    size_t inlineThreshold = 20000;
  };

  /**
   * Makes the references of a NetCDF file.
   *
   * @param netcdfFile A path, http(s)://host/path/file.nc, s3://bucket/key or https://host/bucket/key#mode=s3
   * @param references Gets the text of the reference file
   * @return Empty on success, otherwise the problem
   */
  std::string createReferences(const std::string &netcdfFile, const WriterOptions &options, std::string &references);

  /**
   * Makes the references of a NetCDF file and writes them to a file. The file appears when it is complete: it is written under
   * another name first.
   *
   * @return Empty on success, otherwise the problem
   */
  std::string writeReferenceFile(const std::string &netcdfFile, const WriterOptions &options, const std::string &referenceFile);

} // namespace Kerchunk

#endif
