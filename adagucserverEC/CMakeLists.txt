find_package(LibXml2 REQUIRED)
find_package(Cairo REQUIRED)
find_package(Freetype REQUIRED)
find_package(Fontconfig REQUIRED)
find_package(NetCDF REQUIRED)
find_package(Threads REQUIRED)
find_package(PNG REQUIRED)
find_package(PROJ REQUIRED)
find_package(UDUNITS2 REQUIRED)
find_package(GD REQUIRED)
find_package(CURL)
find_package(HDF5 REQUIRED)
find_package(PostgreSQL REQUIRED)
find_package(TIFF REQUIRED)
find_package(GeoTIFF REQUIRED)
find_package(WebP REQUIRED)
find_package(ZLIB REQUIRED)

add_library(
    adagucserverEC
    CAreaMapper.cpp
    CAreaMapper.h
    CAutoConfigure.cpp
    CAutoConfigure.h
    CAutoResource.cpp
    CAutoResource.h
    CColor.h
    CColor.cpp
    CConvertADAGUCPoint.cpp
    CConvertADAGUCPoint.h
    CConvertADAGUCVector.cpp
    CConvertADAGUCVector.h
    CConvertASCAT.cpp
    CConvertASCAT.h
    CConvertCurvilinear.cpp
    CConvertCurvilinear.h
    CConvertEProfile.cpp
    CConvertEProfile.h
    CConvertGeoJSON.cpp
    CConvertGeoJSON.h
    CConvertHexagon.cpp
    CConvertHexagon.h
    CConvertKNMIH5EchoToppen.cpp
    CConvertKNMIH5EchoToppen.h
    CConvertH5VolScan.cpp
    CConvertH5VolScan.h
    CConvertH5VolScanUtils.cpp
    CConvertH5VolScanUtils.h
    CConvertLatLonGrid.h
    CConvertLatLonGrid.cpp
    CConvertLatLonGridHeader.cpp
    CConvertLatLonGridData.cpp
    CConvertLatLonBnds.h
    CConvertLatLonBnds.cpp
    CConvertLatLonBndsHeader.cpp
    CConvertLatLonBndsData.cpp
    CConvertTROPOMI.cpp
    CConvertTROPOMI.h
    CConvertUGRIDMesh.cpp
    CConvertUGRIDMesh.h
    CConvertLatLonBnds.cpp
    CConvertLatLonBnds.h
    CCreateHistogram.cpp
    CCreateHistogram.h
    CCreateScaleBar.cpp
    CCreateScaleBar.h
    CCreateTiles.cpp
    CCreateTiles.h
    CDBAdapterPostgreSQL.cpp
    CDBAdapterPostgreSQL.h
    CDBFactory.cpp
    CDBFactory.h
    CDBFileScanner.cpp
    CDBFileScanner.h
    CDBFileScannerCleanFiles.cpp
    CDBStore.cpp
    CDBStore.h
    CDFObjectStore.cpp
    CDFObjectStore.h
    handleTileRequest.h
    handleTileRequest.cpp
    utils/LayerMetadataStore.h
    utils/LayerMetadataStore.cpp
    utils/StyleSheetValidation.h
    utils/StyleSheetValidation.cpp
    utils/StyleSheetHandler.h
    utils/StyleSheetHandler.cpp
    utils/XMLGenUtils.h
    utils/XMLGenUtils.cpp
    utils/CXMLTemplates.h
    utils/LayerUtils.h
    utils/LayerUtils.cpp
    utils/DimensionAsLayers.h
    utils/DimensionAsLayers.cpp
    utils/LayerMetadataToJson.h
    utils/LayerMetadataToJson.cpp
    utils/UpdateLayerMetadata.h
    utils/UpdateLayerMetadata.cpp
    utils/ConfigurationUtils.h
    utils/ConfigurationUtils.cpp    
    utils/CRequestUtils.h
    utils/CRequestUtils.cpp
    utils/serverutils.h
    utils/serverutils.cpp
    utils/projectionUtils.h
    utils/projectionUtils.cpp
    utils/writelogfile.h
    utils/writelogfile.cpp
    utils/processCMDArgs.h
    utils/processCMDArgs.cpp
    utils/lintDataset.h
    utils/lintDataset.cpp
    utils/minMax.h
    utils/minMax.cpp
    utils/parseQueryString.h
    utils/parseQueryString.cpp
    utils/getFeatureInfoVirtualForSolarTerminator.h
    utils/getFeatureInfoVirtualForSolarTerminator.cpp
    utils/GeometryUtils.h
    utils/GeometryUtils.cpp
    Types/LayerMetadataType.h
    Types/LayerMetadataType.cpp
    Types/CPointTypes.h
    GenericDataWarper/gdwDrawTriangle.h
    GenericDataWarper/GDWState.h
    GenericDataWarper/GDWDrawFunctionSettings.h
    GenericDataWarper/GDWDrawFunctionSettings.cpp   
    CGenericDataWarper.cpp
    CGenericDataWarper.h
    GenericDataWarper/gdwFindPixelExtent.cpp
    GenericDataWarper/gdwFindPixelExtent.h
    CDataPostProcessors/CDataPostProcessor_AddFeatures.cpp
    CDataPostProcessors/CDataPostProcessor_AddFeatures.h
    CDataPostProcessors/CDataPostProcessor_CDPDBZtoRR.cpp
    CDataPostProcessors/CDataPostProcessor_CDPDBZtoRR.h
    CDataPostProcessors/CDataPostProcessors_MSGCPP.cpp
    CDataPostProcessors/CDataPostProcessors_MSGCPP.h
    CDataPostProcessors/CDPPGoes16Metadata.cpp
    CDataPostProcessors/CDPPGoes16Metadata.h
    CDataPostProcessors/CDataPostProcessor.cpp
    CDataPostProcessors/CDataPostProcessor.h
    CDataPostProcessors/CDataPostProcessor_Beaufort.cpp
    CDataPostProcessors/CDataPostProcessor_Beaufort.h
    CDataPostProcessors/CDataPostProcessor_ClipMinMax.cpp
    CDataPostProcessors/CDataPostProcessor_ClipMinMax.h
    CDataPostProcessors/CDataPostProcessor_ConvertUnits.cpp
    CDataPostProcessors/CDataPostProcessor_ConvertUnits.h
    CDataPostProcessors/CDataPostProcessor_IncludeLayer.cpp
    CDataPostProcessors/CDataPostProcessor_IncludeLayer.h
    CDataPostProcessors/CDataPostProcessor_Operator.cpp
    CDataPostProcessors/CDataPostProcessor_Operator.h
    CDataPostProcessors/CDataPostProcessor_SolarTerminator.h
    CDataPostProcessors/CDataPostProcessor_SolarTerminator.cpp
    CDataPostProcessors/CDataPostProcessor_UnitsUtils.cpp
    CDataPostProcessors/CDataPostProcessor_UnitsUtils.h
    CDataPostProcessors/solar/solar_terminator.h
    CDataPostProcessors/solar/solar_terminator.cpp
    CDataPostProcessors/CDataPostProcessor_WFP.h
    CDataPostProcessors/CDataPostProcessor_WFP.cpp
    CDataPostProcessors/CDataPostProcessor_UVComponents.h
    CDataPostProcessors/CDataPostProcessor_UVComponents.cpp
    CDataPostProcessors/CDataPostProcessor_FilterDataObjects.h
    CDataPostProcessors/CDataPostProcessor_FilterDataObjects.cpp
    CDataPostProcessors/CDataPostProcessor_MetadataVariable.h
    CDataPostProcessors/CDataPostProcessor_MetadataVariable.cpp
    CDataPostProcessors/CDataPostProcessor_PointsFromFeature.h
    CDataPostProcessors/CDataPostProcessor_PointsFromFeature.cpp
    CDataPostProcessors/CDataPostProcessor_PointsFromGrid.h
    CDataPostProcessors/CDataPostProcessor_PointsFromGrid.cpp
    CDataPostProcessors/CDataPostProcessor_AddDataObject.h
    CDataPostProcessors/CDataPostProcessor_AddDataObject.cpp
    CDataReader.cpp
    CDataReader.h
    CDataSource.cpp
    CDataSource.h
    CDrawFunction.h
    CDrawImage.cpp
    CDrawImage.h
    CFillTriangle.cpp
    CFillTriangle.h
    CGridFileDataWriter.cpp
    CGridFileDataWriter.h
    GridFileWriters/GridFileData.h
    GridFileWriters/AAIGridWriter.cpp
    GridFileWriters/AAIGridWriter.h
    GridFileWriters/GeoTiffGeoKeys.cpp
    GridFileWriters/GeoTiffGeoKeys.h
    GridFileWriters/GeoTiffWriter.cpp
    GridFileWriters/GeoTiffWriter.h
    CGeoJSONData.cpp
    CGeoJSONData.h
    CGetFileInfo.cpp
    CGetFileInfo.h
    CHandleMetadata.cpp
    CHandleMetadata.h
    CImageDataWriter.cpp
    CImageDataWriter.h
    CImageWarper.cpp
    CImageWarper.h
    CImgRenderPolylines.cpp
    CImgRenderPolylines.h
    CImgRenderStippling.cpp
    CImgRenderStippling.h
    CImgRenderers/CImgRenderPoints.cpp
    CImgRenderers/CImgRenderPoints.h
    CImgRenderers/getPointStyle.h
    CImgRenderers/getPointStyle.cpp
    CImgRenderers/getVectorStyle.h
    CImgRenderers/getVectorStyle.cpp
    CImgWarpBoolean.cpp
    CImgWarpBoolean.h
    CImgWarpGeneric/CImgWarpGeneric.cpp
    CImgWarpGeneric/CImgWarpGeneric.h
    CImgWarpHillShaded.cpp
    CImgWarpHillShaded.h
    CImgWarpNearestNeighbour.cpp
    CImgWarpNearestNeighbour.h
    CImgWarpNearestRGBA.cpp
    CImgWarpNearestRGBA.h
    CImgRenderFieldVectors.h
    CImgRenderFieldVectors.cpp
    CLegendRenderers/CCreateLegend.cpp
    CLegendRenderers/CCreateLegend.h
    CLegendRenderers/numericutils.cpp
    CLegendRenderers/numericutils.h
    CMakeEProfile.cpp
    CMakeEProfile.h
    CMakeJSONTimeSeries.cpp
    CMakeJSONTimeSeries.h
    CNetCDFDataWriter.cpp
    CNetCDFDataWriter.h
    COGCDims.cpp
    COGCDims.h
    COctTreeColorQuantizer.cpp
    COctTreeColorQuantizer.h
    COpenDAPHandler.cpp
    COpenDAPHandler.h
    CPGSQLDB.cpp
    CPGSQLDB.h
    CRectangleText.cpp
    CRectangleText.h
    CRequest.cpp
    CRequest.h
    CServerError.cpp
    CServerError.h
    CServerParams.cpp
    CServerParams.h
    CStyleConfiguration.cpp
    CStyleConfiguration.h
    CUniqueRequests/CURTypes.h
    CUniqueRequests/requestUtils.h
    CUniqueRequests/requestUtils.cpp
    CUniqueRequests/CURUniqueRequests.h
    CUniqueRequests/CURUniqueRequests.cpp
    CUniqueRequests/trajectory.cpp
    CUniqueRequests/trajectory.h
    CUniqueRequests/trajectorySampling.cpp
    CUniqueRequests/trajectorySampling.h
    CXMLGen.cpp
    CXMLGen.h
    CXMLSerializerInterface.cpp
    CXMLSerializerInterface.h
    json.c
    json.h
    LayerTypeLiveUpdate/LayerTypeLiveUpdate.cpp
    LayerTypeLiveUpdate/LayerTypeLiveUpdate.h
    Types/GeoParameters.cpp
    Types/GeoParameters.h
    Types/ProjectionStore.h
    Types/ProjectionStore.cpp
    testadagucserver.cpp
    testtimeutils.cpp
    timeutils.cpp
    timeutils.h
    CImageOperators/smoothRasterField.h
    CImageOperators/smoothRasterField.cpp
    CImageOperators/drawContour.h
    CImageOperators/drawContour.cpp
    write_png.cpp
    write_png.h
    write_png32.cpp
    write_png32.h
    write_webp.cpp
    write_webp.h
    fork_server.h
    fork_server.cpp
)

target_include_directories(adagucserverEC PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${Cairo_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS} ${PostgreSQL_INCLUDE_DIRS} ${GeoTIFF_INCLUDE_DIRS} ${PROJ_INCLUDE_DIR})
target_link_libraries(adagucserverEC CCDFDataModel hclasses ${NetCDF_LIBRARIES} ${HDF5_LIBRARIES} ${Cairo_LIBRARIES} Fontconfig::Fontconfig ${LIBXML2_LIBRARY} Threads::Threads ${PNG_LIBRARY} ${PROJ_LIBRARIES} ${UDUNITS2_LIBRARIES} ${GD_LIBRARIES} ${CURL_LIBRARIES} ${GeoTIFF_LIBRARIES} TIFF::TIFF ${PostgreSQL_LIBRARIES} ${WebP_LIBRARIES} ZLIB::ZLIB)

# Build unit test executable
<<<<<<< HEAD
add_executable(testadagucserver testadagucserver.cpp testnetcdfdatawriter.cpp)
=======
add_executable(testadagucserver testadagucserver.cpp testgdwfindpixelextent.cpp)
>>>>>>> a9e7fe6492281223a35d60a36bb7e830d5e89564
target_link_libraries(testadagucserver PRIVATE adagucserverEC CCDFDataModel hclasses CppUnitLite)

# Build unit tests for timeutils
add_executable(testtimeutils testtimeutils.cpp)
target_link_libraries(testtimeutils PRIVATE adagucserverEC hclasses CppUnitLite)
