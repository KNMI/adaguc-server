/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reader for Zarr v2 and v3 stores, on disk or over HTTP(S) / S3
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-11-19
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

#ifndef CCDFZARRIO_H
#define CCDFZARRIO_H

#include <map>
#include <memory>
#include <string>
#include "CCDFReader.h"

namespace Zarr {
  class Store;
  class ChunkCache;
  struct Array;
  /** Chunks as stored, by key: whether the chunk exists, and its data */
  typedef std::map<std::string, std::pair<bool, std::string>> PrefetchedChunks;
} // namespace Zarr

/** The global attribute that the reader adds to the data model, to tell that the data was read by this reader */
#define ZARR_READER_ATTRIBUTE_NAME "adaguc_data_reader"
#define ZARR_READER_ATTRIBUTE_VALUE "ADAGUC-ZARR"

/**
 * Reads Zarr v2 and v3 stores into the CDF data model, like the NetCDF library presents them:
 * - Arrays become variables, named by their path in the store (group/name). The dimensions come from the _ARRAY_DIMENSIONS
 *   attribute that xarray writes, or from the dimension references of NCZarr; in Zarr v3 from the dimension_names of the array.
 * - The metadata of a Zarr v2 store is read with one request from the consolidated metadata (.zmetadata), or else from the
 *   .zgroup, .zarray and .zattrs of every group and array.
 * - The metadata of a Zarr v3 store is read from the zarr.json of the root group when that holds the consolidated metadata, as
 *   zarr-python writes it, or else from the zarr.json of every group and array. It is looked for when there is no .zmetadata.
 * - The coordinate variables and single values in one small chunk are fetched at the same time when the store is opened.
 * - Reading data only fetches the chunks that hold the requested part. They are fetched in parallel, and decoded on a pool
 *   of threads. A chunk that does not exist holds only the fill value.
 * - When a Zarr v2 array has a fill_value but no _FillValue attribute, the fill_value becomes the _FillValue, like xarray does.
 *   Not in Zarr v3, where every array has a fill_value: there xarray writes the _FillValue as an attribute, for floating point
 *   data as the base64 text of the value, which is read as that value.
 * - The global attribute adaguc_data_reader = "ADAGUC-ZARR" tells that the data was read by this reader.
 *
 * Supported in Zarr v2: numeric and boolean data types in both byte orders, fixed length (S, U) and variable length (vlen-utf8)
 * strings, C and F order, the zlib, gzip, zstd and blosc compressors and the shuffle filter.
 * Supported in Zarr v3: the data types bool, int8 to int64, uint8 to uint64, float32, float64, numpy.datetime64 and
 * numpy.timedelta64 (as their integer values), string, null_terminated_bytes and fixed_length_utf32; the codecs bytes (both
 * byte orders), transpose, vlen-utf8, gzip, zstd, blosc and crc32c (not verified), and the zlib, gzip, zstd, blosc, shuffle and
 * bitround codecs of numcodecs; chunk keys like c/0/1 (default) and like 0.1 (v2). Not supported: sharding (sharding_indexed),
 * for which chunks would have to be fetched as byte ranges of a shard.
 *
 * - Decoded chunks are kept for the next reads of the store, so a chunk that spans more than one read, like a chunk with all
 *   levels when the levels are read one by one, is fetched and decoded once.
 * - What is fetched when a store over HTTP(S) or S3 is opened, its consolidated metadata and coordinate variables, can be kept
 *   on disk for the next processes that open the same store, see zarr/ZarrMetadataCache.h. Off by default.
 *
 * Settings: ADAGUC_ZARR_MAX_CONNECTIONS (default 16) limits the requests at the same time, ADAGUC_ZARR_THREADS (default the
 * number of processors, at most 8) the threads that decode chunks, ADAGUC_CHUNK_CACHE_MB (default 16, 0 to disable)
 * the size of the decoded chunks kept per opened store, see CDFReader::getChunkCacheSizeFromEnvironment,
 * ADAGUC_ZARR_METADATA_CACHE_SECONDS (default 0, off) how long an opened store is kept on disk in ADAGUC_TMP.
 */
class CDFZarrReader : public CDFReader {
public:
  CDFZarrReader();
  ~CDFZarrReader();
  int open(const char *fileName);
  int close();
  int _readVariableData(CDF::Variable *var, CDFType type);
  int _readVariableData(CDF::Variable *var, CDFType type, size_t *start, size_t *count, ptrdiff_t *stride);

  /** True when the location is a Zarr store that this reader opens, see Zarr::isZarrLocation */
  static bool isZarrLocation(const std::string &location);

private:
  std::unique_ptr<Zarr::Store> store;
  std::map<std::string, std::shared_ptr<Zarr::Array>> arrays; // By variable name
  Zarr::PrefetchedChunks prefetchedChunks;                     // Fetched when the store was opened, see prefetchSmallArrays
  std::unique_ptr<Zarr::ChunkCache> chunkCache;                // Decoded chunks, see ADAGUC_CHUNK_CACHE_MB

  /**
   * Fetches the coordinate variables and single values that are stored in one small chunk, all at the same time.
   * @return False when they could not be fetched; they are then fetched when they are read.
   */
  bool prefetchSmallArrays();
};

#endif
