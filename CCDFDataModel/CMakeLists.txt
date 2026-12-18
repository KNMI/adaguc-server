find_package(LibXml2 REQUIRED)
find_package(NetCDF REQUIRED)
find_package(HDF5 REQUIRED)
find_package(UDUNITS2 REQUIRED)
find_package(PNG REQUIRED)
find_package(PROJ REQUIRED)
# Reading from HTTP(S) and S3 (objectstore/): signing requests for S3 needs libcurl 7.75
find_package(CURL 7.75 REQUIRED)
find_package(ZLIB REQUIRED)

# Optional compressors for the chunks that kerchunk references point to
find_path(ZSTD_INCLUDE_DIR zstd.h)
find_library(ZSTD_LIBRARY zstd)
find_path(BLOSC_INCLUDE_DIR blosc.h)
find_library(BLOSC_LIBRARY blosc)

add_library(CCDFDataModel
    traceTimings/traceTimings.h
    traceTimings/traceTimings.cpp
    traceTimings/traceTimingsTests.cpp
    CCDFDataModel.h
    CCDFNetCDFIO.h
    CCDFAttribute.h
    CCDFAttribute.cpp
    CCDFDimension.h
    CCDFDimension.cpp
    CCDFReader.h
    CCDFReader.cpp
    CDFCopyData.h
    CDFCopyData.cpp
    CReadPNG.h
    CReadPNG.cpp
    CCDFPNGIO.h
    CCDFPNGIO.cpp
    CTime.h
    CCDFHDF5IO.h
    CProj4ToCF.h
    CCDFVariable.h
    CCDFObject.h
    CCDFTypes.h
    CCDFStore.h
    CCDFGeoJSONIO.h
    CCDFCSVReader.h
    ProjCache.h
    CCDFDataModel.cpp
    CCDFNetCDFIO.cpp
    CTime.cpp
    CCDFHDF5IO.cpp
    CCDFHDF5IO_ODIM.cpp
    CProj4ToCF.cpp
    CCDFVariable.cpp
    CCDFObject.cpp
    CCDFTypes.cpp
    CCDFStore.cpp
    CCDFGeoJSONIO.cpp
    CCDFCSVReader.cpp
    ProjCache.cpp
    utils.cpp
    cdfVariableCache.h
    cdfVariableCache.cpp
    chunkCacheSize.h
    chunkCacheSize.cpp
    CCDFKerchunkIO.h
    CCDFKerchunkIO.cpp
    kerchunk/KerchunkReferences.h
    kerchunk/KerchunkReferences.cpp
    kerchunk/KerchunkCodecs.h
    kerchunk/KerchunkCodecs.cpp
    kerchunk/KerchunkChunkCache.h
    kerchunk/KerchunkChunkCache.cpp
    kerchunk/KerchunkWriter.h
    kerchunk/KerchunkWriter.cpp
    objectstore/ByteRangeReader.h
    objectstore/ByteRangeReader.cpp
    objectstore/BufferedFile.h
    objectstore/BufferedFile.cpp
    objectstore/Hdf5BufferedFileDriver.h
    objectstore/Hdf5BufferedFileDriver.cpp
    objectstore/S3Credentials.h
    objectstore/S3Credentials.cpp
    objectstore/ObjectStoreUtils.h
    objectstore/ObjectStoreUtils.cpp
)

target_include_directories(CCDFDataModel PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${LIBXML2_INCLUDE_DIR} ${HDF5_INCLUDE_DIR} ${PROJ_INCLUDE_DIR} ${CURL_INCLUDE_DIRS})
target_link_libraries(CCDFDataModel hclasses ${NetCDF_LIBRARIES} ${HDF5_LIBRARIES} ${UDUNITS2_LIBRARIES} ${NetCDF_LIBRARIES} ${HDF5_LIBRARIES} ${LIBXML2_LIBRARY} ${PNG_LIBRARY} ${PROJ_LIBRARY} ${CURL_LIBRARIES} ZLIB::ZLIB)

if(ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
  MESSAGE(STATUS "Kerchunk: zstd enabled (${ZSTD_LIBRARY})")
  target_compile_definitions(CCDFDataModel PRIVATE ADAGUC_HAVE_ZSTD)
  target_include_directories(CCDFDataModel PRIVATE ${ZSTD_INCLUDE_DIR})
  target_link_libraries(CCDFDataModel ${ZSTD_LIBRARY})
else()
  MESSAGE(STATUS "Kerchunk: zstd not found, chunks compressed with zstd cannot be read")
endif()
if(BLOSC_INCLUDE_DIR AND BLOSC_LIBRARY)
  MESSAGE(STATUS "Kerchunk: blosc enabled (${BLOSC_LIBRARY})")
  target_compile_definitions(CCDFDataModel PRIVATE ADAGUC_HAVE_BLOSC)
  target_include_directories(CCDFDataModel PRIVATE ${BLOSC_INCLUDE_DIR})
  target_link_libraries(CCDFDataModel ${BLOSC_LIBRARY})
else()
  MESSAGE(STATUS "Kerchunk: blosc not found, chunks compressed with blosc cannot be read")
endif()

# Build unit test executable
add_executable(testccdfdatamodel testccdfdatamodel.cpp)
target_link_libraries(testccdfdatamodel PRIVATE CCDFDataModel hclasses)

add_test(NAME testccdfdatamodel COMMAND "testccdfdatamodel" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# The reader of kerchunk references has its own unit test executable
add_executable(testkerchunk testkerchunk.cpp)
target_link_libraries(testkerchunk PRIVATE CCDFDataModel hclasses ZLIB::ZLIB)
add_test(NAME testkerchunk COMMAND "testkerchunk" WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(traceTimingsTests traceTimingsTests)
add_executable(traceTimingsTests traceTimings/traceTimingsTests.cpp)
target_link_libraries(traceTimingsTests PRIVATE adagucserverEC hclasses CppUnitLite)
