/******************************************************************************
 *
 * Project:  Helper classes
 * Purpose:  Generic functions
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

#ifndef CDirReader_H
#define CDirReader_H

#include <string>
#include <vector>
#include <map>

#define CDIRREADER_INCLUDE_FILES 1
#define CDIRREADER_INCLUDE_DIRECTORIES 2

static std::map<std::string, std::string> lookupTableFileModificationDateMap;
class CDirReader {
private:
  int _ReadDir(const char *directory, const char *ext_filter, int recursive);
  int _listDirRecursive(const char *directory, const char *ext_filter);
  std::string currentDir;

public:
  std::vector<std::string> fileList;
  CDirReader();
  ~CDirReader();
  /**
   * Lists a directory recursive for given filter. Results are placed in fileList.
   *
   * @param directory The directory to read
   * @param ext_filter POSIX regexp indicating the filter to use for inluding files in the response
   * returns: Zero on success, non-zero on error.
   */
  int listDirRecursive(const char *directory, const char *ext_filter);
  /** Static function to list a dir recursive. Results are returned in a vector
   *
   * @param directory The directory to read
   * @param recursive Whether it should recurse into directories
   * @param ext_filter POSIX regexp indicating the filter to use for inluding files in the response
   * @param filesAndOrDirs Can be CDIRREADER_INCLUDE_FILES, CDIRREADER_INCLUDE_DIRECTORIES or both
   * @param exceptionOnError Whether it should raise an exception if something goes wrong
   * @returns: A vector with strings, listing the fullpath of the directory(ies)
   */
  static const std::vector<std::string> listDir(const char *directory, bool recursive = false, const char *ext_filter = nullptr, int filesAndOrDirs = CDIRREADER_INCLUDE_FILES,
                                                bool exceptionOnError = false);

  static bool isDir(const char *fileName);

  static bool isFile(const char *fileName);
  /**
   * Create a public directory writable for everybody
   * A directory chain can also be given (like mkdir -p)
   * @param dirname
   */
  static void makePublicDirectory(const char *dirname);

  static void compareLists(std::vector<std::string> a, std::vector<std::string> b, void (*handleMissing)(std::string), void (*handleNew)(std::string));
};

class CCachedDirReader {
private:
  static std::map<std::string, CDirReader *> dirReaderMap;

public:
  static void free();
  static CDirReader *getDirReader(const char *directory, const char *ext_filter);
  static void removeFileFromCachedList(std::string fileToRemove);
};

/* True for locations of the form scheme://..., like https://host/bucket/file.json#mode=kerchunk,s3 */
bool isUrl(const std::string &location);

/* Removes the double //'s from the string and makes sure that the string does not end with a /. URLs (scheme://...) are returned as they are. */
std::string makeCleanPath(const std::string &_path);

std::string getFileDateUnCached(const std::string &file);

std::string getFileDate(const std::string &fileName);

/* Sets what getFileDate gives for a file that is not on the file system, like an object in a S3 bucket: its modification date as YYYY-MM-DDThh:mm:ssZ */
void setFileDate(const std::string &fileName, const std::string &fileDate);

#endif
