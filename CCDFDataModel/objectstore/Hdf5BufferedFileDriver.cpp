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

#include "Hdf5BufferedFileDriver.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>
#if H5_VERSION_GE(1, 13, 0)
// The types that a file driver is made of; they were in H5FDpublic.h before
#include <H5FDdevelop.h>
#endif

namespace ObjectStore {
  namespace {

    /* What HDF5 keeps of an open file. HDF5 fills in the first member, which has to be the first. */
    struct DriverFile {
      H5FD_t base;
      BufferedFile *file;
      haddr_t endOfAddresses;
    };

    /* What openHdf5File gives the driver through the file access properties; HDF5 copies it as bytes */
    struct DriverProperties {
      BufferedFile *file;
    };

    H5FD_t *openFile(const char *, unsigned flags, hid_t accessProperties, haddr_t) {
      // Reading only
      if ((flags & H5F_ACC_RDWR) != 0) return nullptr;
      const auto *properties = static_cast<const DriverProperties *>(H5Pget_driver_info(accessProperties));
      if (properties == nullptr || properties->file == nullptr) return nullptr;
      auto *driverFile = static_cast<DriverFile *>(calloc(1, sizeof(DriverFile)));
      if (driverFile == nullptr) return nullptr;
      driverFile->file = properties->file;
      return &driverFile->base;
    }

    herr_t closeFile(H5FD_t *file) {
      free(file);
      return 0;
    }

    herr_t query(const H5FD_t *, unsigned long *flags) {
      // HDF5 may read raw data through its own buffer, which saves requests for small datasets
      if (flags != nullptr) *flags = H5FD_FEAT_DATA_SIEVE;
      return 0;
    }

    haddr_t getEndOfAddresses(const H5FD_t *file, H5FD_mem_t) { return reinterpret_cast<const DriverFile *>(file)->endOfAddresses; }

    herr_t setEndOfAddresses(H5FD_t *file, H5FD_mem_t, haddr_t address) {
      reinterpret_cast<DriverFile *>(file)->endOfAddresses = address;
      return 0;
    }

    haddr_t getEndOfFile(const H5FD_t *file, H5FD_mem_t) { return reinterpret_cast<const DriverFile *>(file)->file->getSize(); }

    uint64_t getLittleEndian(const unsigned char *bytes, size_t numBytes) {
      uint64_t value = 0;
      for (size_t byte = numBytes; byte-- > 0;) value = (value << 8) | bytes[byte];
      return value;
    }

    /**
     * Reads ahead in the index of the chunks of a dataset, which the NetCDF library writes as a tree (a version 1 B-tree of
     * HDF5). Its nodes are spread over the file, between the chunks, and HDF5 reads them one after the other: for a dataset
     * with thousands of chunks that is more than a hundred requests, each waiting for the one before. A node that is not a
     * leaf has the addresses of the nodes under it, so when HDF5 has read such a node, those are read here, at the same time.
     *
     * This only fills the BufferedFile with blocks that are likely to be read next. What HDF5 reads is always what is in
     * the file, so a node that is taken for something that it is not costs requests, and nothing else.
     *
     * A node, with addresses of 8 bytes: "TREE", the type (1 for chunks), the level (0 for a leaf), the number of entries (2
     * bytes), the addresses of the nodes left and right of it, and then a key and the address of a child for every entry,
     * with one more key at the end. A key is the size of a chunk (4 bytes), its filter mask (4 bytes), and its offset in
     * every dimension plus one that is always 0 (8 bytes each). See "Version 1 B-trees" in the HDF5 file format
     * specification: https://support.hdfgroup.org/documentation/hdf5/latest/_f_m_t3.html
     */
    void readAheadInChunkIndex(BufferedFile &file, const unsigned char *node, size_t nodeSize) {
      const size_t HEADER_SIZE = 24, ADDRESS_SIZE = 8;
      if (nodeSize < HEADER_SIZE || memcmp(node, "TREE", 4) != 0 || node[4] != 1 || node[5] == 0) return;
      const size_t numEntries = getLittleEndian(node + 6, 2);
      // The node does not say how many dimensions the dataset has: it is the number that the node fits with
      for (size_t rank = 1; rank <= H5S_MAX_RANK; rank++) {
        const size_t keySize = 8 + 8 * (rank + 1), entrySize = keySize + ADDRESS_SIZE;
        if (nodeSize < HEADER_SIZE + keySize || (nodeSize - HEADER_SIZE - keySize) % entrySize != 0) continue;
        if (numEntries == 0 || numEntries > (nodeSize - HEADER_SIZE - keySize) / entrySize) continue;
        std::vector<uint64_t> children;
        bool fits = true;
        for (size_t entry = 0; entry < numEntries && fits; entry++) {
          const unsigned char *key = node + HEADER_SIZE + entry * entrySize;
          const uint64_t child = getLittleEndian(key + keySize, ADDRESS_SIZE);
          const bool isNew = std::find(children.begin(), children.end(), child) == children.end();
          // The last offset of a key is 0, and a child is a node in the file that is not there yet
          fits = getLittleEndian(key + keySize - 8, 8) == 0 && child != 0 && child < file.getSize() && nodeSize <= file.getSize() - child && isNew;
          children.push_back(child);
        }
        if (!fits) continue;
        // When this fails, the read of HDF5 that needs the block fails too, and that is the one that is reported
        file.prefetch(children, nodeSize);
        return;
      }
    }

    herr_t readFile(H5FD_t *file, H5FD_mem_t, hid_t, haddr_t address, size_t size, void *buffer) {
      BufferedFile &bufferedFile = *reinterpret_cast<DriverFile *>(file)->file;
      if (address == HADDR_UNDEF) return -1;
      // Like the driver of HDF5 for files on disk: what lies beyond the end of the file reads as zeros
      const uint64_t fileSize = bufferedFile.getSize();
      const uint64_t available = address >= fileSize ? 0 : std::min<uint64_t>(size, fileSize - address);
      if (available < size) memset(static_cast<char *>(buffer) + available, 0, size - available);
      if (bufferedFile.read(address, available, static_cast<char *>(buffer)) != 0) return -1;
      readAheadInChunkIndex(bufferedFile, static_cast<const unsigned char *>(buffer), available);
      return 0;
    }

    /* HDF5 wants a driver to have this, also when files are only read */
    herr_t writeFile(H5FD_t *, H5FD_mem_t, hid_t, haddr_t, size_t, const void *) { return -1; }

    /* The identifier of the driver, which is registered with HDF5 the first time; negative on failure */
    hid_t getDriver() {
      static hid_t driver = -1;
      if (driver >= 0) return driver;
      // Lives as long as the process: HDF5 keeps the pointer
      static H5FD_class_t driverClass = {};
#if H5_VERSION_GE(1, 13, 0)
      driverClass.version = H5FD_CLASS_VERSION;
      // The numbers from 256 to 511 are for drivers that are not registered with The HDF Group
      driverClass.value = (H5FD_class_value_t)373;
#endif
      driverClass.name = "adaguc_buffered_file";
      driverClass.maxaddr = (haddr_t)1 << 62;
      driverClass.fc_degree = H5F_CLOSE_WEAK;
      driverClass.fapl_size = sizeof(DriverProperties);
      driverClass.open = openFile;
      driverClass.close = closeFile;
      driverClass.query = query;
      driverClass.get_eoa = getEndOfAddresses;
      driverClass.set_eoa = setEndOfAddresses;
      driverClass.get_eof = getEndOfFile;
      driverClass.read = readFile;
      driverClass.write = writeFile;
      const H5FD_mem_t freeListMap[H5FD_MEM_NTYPES] = H5FD_FLMAP_DICHOTOMY;
      memcpy(driverClass.fl_map, freeListMap, sizeof(freeListMap));
      driver = H5FDregister(&driverClass);
      return driver;
    }
  } // namespace

  hid_t openHdf5File(BufferedFile &file) {
    const hid_t driver = getDriver();
    if (driver < 0) return -1;
    const hid_t accessProperties = H5Pcreate(H5P_FILE_ACCESS);
    if (accessProperties < 0) return -1;
    const DriverProperties properties = {&file};
    hid_t hdf5File = -1;
    if (H5Pset_driver(accessProperties, driver, &properties) >= 0) hdf5File = H5Fopen(file.getUrl().c_str(), H5F_ACC_RDONLY, accessProperties);
    H5Pclose(accessProperties);
    return hdf5File;
  }

} // namespace ObjectStore
