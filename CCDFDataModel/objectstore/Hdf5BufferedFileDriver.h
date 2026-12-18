/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Lets the HDF5 library read a file on disk or an object over HTTP(S) with range requests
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

#ifndef OBJECTSTOREHDF5BUFFEREDFILEDRIVER_H
#define OBJECTSTOREHDF5BUFFEREDFILEDRIVER_H

#include "BufferedFile.h"

#include <hdf5.h>

namespace ObjectStore {

  /**
   * Opens a BufferedFile with the HDF5 library, for reading. HDF5 then reads the file through the BufferedFile, so with range
   * requests when it is an object over HTTP(S) or on S3: only the blocks that have what HDF5 asks for are read.
   *
   * This is a virtual file driver of HDF5, like the ROS3 driver that HDF5 can be built with. It is used instead of that one
   * because it is there in every build of HDF5, and because it reads with the code and the credentials that adaguc-server
   * reads all objects with.
   *
   * @param file Has to be open, and has to stay until the HDF5 file is closed
   * @return The identifier of the HDF5 file, to close with H5Fclose, or negative on failure
   */
  hid_t openHdf5File(BufferedFile &file);

} // namespace ObjectStore

#endif
