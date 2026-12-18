/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  The size of the chunk caches of the readers, from the environment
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

#ifndef CHUNKCACHESIZE_H
#define CHUNKCACHESIZE_H

#include <cstddef>

/**
 * The size in bytes of the chunk cache asked with the environment variable ADAGUC_CHUNK_CACHE_MB (megabytes), or 0 when it is
 * not set or not a whole number above 0: then a reader keeps its default.
 *
 * Readers that keep decoded chunks in memory use it, so that one setting holds for a file however it is read: the NetCDF
 * reader for the chunk cache of the NetCDF library, and the kerchunk reader for its own.
 */
size_t getChunkCacheSizeFromEnvironment();

#endif
