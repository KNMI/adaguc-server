/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reads a kerchunk reference file: where the chunks of the arrays of other files are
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

#ifndef KERCHUNKREFERENCES_H
#define KERCHUNKREFERENCES_H

#include "json.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * A kerchunk reference file describes one or more files, like NetCDF3 and NetCDF4 files, as a Zarr v2 store: it holds the
 * metadata of the arrays (.zarray, .zattrs) and, for every chunk, in which file the chunk is, at which offset, and how long it
 * is. With it the data is read with range requests, without the library of the format of the file. Small arrays, like
 * coordinates, are often in the reference file itself. See https://fsspec.github.io/kerchunk/spec.html
 *
 * This reads reference files in JSON, version 1 ({"version": 1, "refs": {...}}) and version 0 (only the references), as written
 * by kerchunk and by VirtualiZarr. The templates of version 1 are filled in; generated references ("gen") and references in
 * Parquet are not supported.
 *
 * Location of a reference file:
 *
 *   /data/file.nc.kerchunk.json                                 on disk; any name with <DataReader>KERCHUNK</DataReader>
 *   https://<host>/<path>/file.json#mode=kerchunk               over HTTP(S)
 *   https://<host>/<bucket>/<key>#mode=kerchunk,s3              on S3: signed when there are credentials, see objectstore/S3Credentials.h
 *   s3://<bucket>/<key>#mode=kerchunk                           on S3, at the endpoint in AWS_ENDPOINT_URL_S3 or AWS_ENDPOINT_URL
 *
 * The files that the references point to:
 *
 *   https://... or http://...       read with range requests
 *   s3://<bucket>/<key>             on the S3 endpoint of the reference file (mode s3), else the endpoint in the environment
 *   /absolute/path or file:///path  on disk, only for a reference file that is on disk itself
 *   relative/path                   relative to the directory or URL of the reference file. This is not in the kerchunk
 *                                   specification (fsspec takes it relative to the working directory), but it lets a
 *                                   reference file be moved along with the file it describes.
 */
namespace Kerchunk {

  /**
   * True when the location is read as a kerchunk reference file without being told so: it has kerchunk in the mode of its
   * fragment, or it has no fragment and its name ends in .kerchunk.json
   */
  bool isKerchunkLocation(const std::string &location);

  /** A file that references point to */
  struct ReferencedFile {
    std::string url;      // http(s) URL, or a path on disk
    std::string s3Region; // Not empty: an object on S3, see ObjectStore::ByteRange
  };

  /** Where a chunk is */
  struct ChunkReference {
    uint32_t file = 0; // Index in References::files
    uint64_t offset = 0;
    uint64_t length = 0; // 0: the whole file
  };

  struct References {
    std::string location;                                      // Of the reference file, for messages
    std::map<std::string, nlohmann::ordered_json> metadata;    // .zattrs, <array>/.zarray, <array>/.zattrs
    std::vector<ReferencedFile> files;                         // The files that chunks are in
    std::unordered_map<std::string, ChunkReference> chunks;    // Chunk key, like temperature/0.0.1, to where it is
    std::unordered_map<std::string, std::string> inlineChunks; // Chunks that are in the reference file itself
  };

  /**
   * Says of a file that references point to whether it may be read: empty when it may, otherwise the problem. The problem
   * is shown to who did the request, so it must not tell where files are or which files exist.
   */
  using ReferencedFileCheck = std::function<std::string(const ReferencedFile &file)>;

  /**
   * Sets a check that every file has to pass that the reference files point to which are read from now on in this process:
   * a reference file with a file that does not pass is not read at all. For where the reference file itself is not trusted,
   * like an automatic resource. Without a check (the default, or after setting an empty one) any file can be pointed to.
   */
  void setReferencedFileCheck(ReferencedFileCheck check);

  /**
   * Logs a problem with a reference file and returns 1. The log gets the location of the reference file and the detail, like
   * the file that a reference points to; the error, which adaguc-server also shows to who did the request, only has the
   * problem: where the files are is not for them.
   */
  int logProblem(const std::string &location, const std::string &problem, const std::string &detail = "");

  /** Reads and parses a reference file. Returns 0 on success, otherwise nonzero with the error logged. */
  int readReferences(const std::string &location, References &references);

  /**
   * Where a file is read from that is given like the location of a reference file: a path on disk, file://, http(s)://
   * (on S3 with #mode=s3) or s3://<bucket>/<key>.
   *
   * @return Empty on success, otherwise the problem
   */
  std::string resolveFile(const std::string &location, ReferencedFile &file);

  /** Parses the text of a reference file that was read from location. Returns 0 on success, otherwise nonzero with the error logged. */
  int parseReferences(std::string &text, const std::string &location, References &references);

  /** Parses JSON as Python writes it: NaN, Infinity and -Infinity are read as strings. Returns false with the error logged. */
  bool parseJson(const std::string &text, nlohmann::ordered_json &result, const std::string &description);

} // namespace Kerchunk

#endif
