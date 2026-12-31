include(GenerateExportHeader)

set(FV_CORE_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/include")
configure_file(version.h.in "${FV_CORE_GENERATED_INCLUDE}/fv/core/version.h" @ONLY)

# Shared, as the viewer's plugins need; static only with FV_CORE_STATIC (the
# portable server), so a static Qt Core is never linked twice.
if(FV_CORE_STATIC)
  set(_fv_core_type STATIC)
else()
  set(_fv_core_type SHARED)
endif()
add_library(fvcore ${_fv_core_type}
  include/fv/core/BuildInfo.h
  include/fv/core/ColorMap.h
  include/fv/core/ColorMapFile.h
  include/fv/core/ColorMapLibrary.h
  include/fv/core/Config.h
  include/fv/core/ConfigCli.h
  include/fv/core/Profile.h
  include/fv/core/ProfileLayout.h
  include/fv/core/Display.h
  include/fv/core/FileLoad.h
  include/fv/core/Frame.h
  include/fv/core/Geometry.h
  include/fv/core/ImageDocument.h
  include/fv/core/ImageMath.h
  include/fv/core/ImagePlane.h
  include/fv/core/ImageSplit.h
  include/fv/core/Layout.h
  include/fv/core/Metadata.h
  include/fv/core/Ds9Regions.h
  include/fv/core/PluginFolders.h
  include/fv/core/QtPath.h
  include/fv/core/Region.h
  include/fv/core/Render.h
  include/fv/core/Roi.h
  include/fv/core/Series.h
  include/fv/core/Table.h
  include/fv/core/Trim.h
  include/fv/core/Wcs.h
  include/fv/core/ViewMemory.h
  include/fv/core/ViewRecord.h
  include/fv/core/World.h
  include/fv/core/Analysis.h
  include/fv/core/Fit.h
  include/fv/core/CurveFit.h
  include/fv/core/Formula.h
  include/fv/core/Fourier.h
  include/fv/core/FrameServer.h
  include/fv/core/Overscan.h
  include/fv/core/Pyramid.h
  include/fv/core/TileSource.h
  include/fv/core/io/ArchonRawFile.h
  include/fv/core/io/DataFormat.h
  include/fv/core/io/DataSource.h
  include/fv/core/io/FileCache.h
  include/fv/core/io/FilePixels.h
  include/fv/core/io/FitsFile.h
  include/fv/core/io/FormatPlugin.h
  include/fv/core/io/FormatPlugins.h
  include/fv/core/io/Hdf5File.h
  include/fv/core/io/HeaderSections.h
  include/fv/core/io/ImageWriter.h
  include/fv/core/io/Mosaic.h
  include/fv/core/io/MosaicFile.h
  include/fv/core/io/NpyFile.h
  include/fv/core/io/TableWriter.h
  include/fv/core/remote/ArrayCodec.h
  include/fv/core/remote/ConnectionFile.h
  include/fv/core/remote/InternalError.h
  include/fv/core/remote/RemoteApi.h
  include/fv/core/remote/RemoteClient.h
  include/fv/core/remote/RemoteServer.h
  include/fv/core/remote/RemoteTileSource.h
  include/fv/core/remote/RoiSync.h
  include/fv/core/remote/TargetStore.h
  PlaneAccess.h
  RegionGeometry.h
  Statistics.h
  Text.h
  BuildInfo.cpp
  ColorMap.cpp
  ColorMapFile.cpp
  ColorMapLibrary.cpp
  Config.cpp
  Profile.cpp
  ProfileLayout.cpp
  Display.cpp
  FileLoad.cpp
  Frame.cpp
  ImageDocument.cpp
  ImageMath.cpp
  ImageMathKernel.cpp
  ImageMathKernel.h
  ImagePlane.cpp
  Layout.cpp
  PluginFolders.cpp
  Metadata.cpp
  Ds9Regions.cpp
  Region.cpp
  Render.cpp
  Roi.cpp
  Table.cpp
  Trim.cpp
  Wcs.cpp
  ViewMemory.cpp
  ViewRecord.cpp
  World.cpp
  Analysis.cpp
  CurveFit.cpp
  Fit.cpp
  Fourier.cpp
  ImageSplit.cpp
  Series.cpp
  Overscan.cpp
  Pyramid.cpp
  io/ArchonRawFile.cpp
  io/DataFormat.cpp
  io/DataSource.cpp
  io/FitsCommon.h
  io/FileCache.cpp
  io/FilePixels.cpp
  io/FitsFile.cpp
  io/FitsTable.cpp
  io/FormatPlugins.cpp
  io/Hdf5Common.h
  io/Hdf5File.cpp
  io/HeaderSections.cpp
  io/ImageWriter.cpp
  io/Mosaic.cpp
  io/MosaicFile.cpp
  io/NpyFile.cpp
  io/TableCommon.h
  io/TableWriter.cpp
  io/WriteCommon.cpp
  io/WriteCommon.h
  remote/ArrayCodec.cpp
  remote/ConnectionFile.cpp
  remote/InternalError.cpp
  Error.cpp
  remote/ProtoConvert.cpp
  remote/ProtoConvert.h
  remote/RemoteClient.cpp
  remote/RemoteServer.cpp
  remote/RemoteTileSource.cpp
  remote/RoiSync.cpp
  remote/TargetStore.cpp)
add_library(fv::core ALIAS fvcore)

generate_export_header(fvcore
  BASE_NAME FV_CORE
  EXPORT_FILE_NAME "${FV_CORE_GENERATED_INCLUDE}/fv/core/export.h")

target_include_directories(fvcore PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<BUILD_INTERFACE:${FV_CORE_GENERATED_INCLUDE}>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fvoyager>")
target_compile_features(fvcore PUBLIC cxx_std_20)

# Only for the files that use them: the interface changes with every edited header.
set_property(SOURCE PluginFolders.cpp APPEND PROPERTY
  COMPILE_DEFINITIONS FV_PLUGIN_RELATIVE_DIRS="${FV_PLUGIN_RELATIVE_DIRS}")
set_property(SOURCE io/FormatPlugins.cpp APPEND PROPERTY
  COMPILE_DEFINITIONS FV_FORMAT_INTERFACE="${FV_FORMAT_INTERFACE}")

# fvcore must never depend on Qt Widgets (headless graph execution, API server).
target_link_libraries(fvcore
  PUBLIC
    Qt6::Core
    # Installed (cmake/FVSdk.cmake), DIPlib by its own name.
    "$<BUILD_INTERFACE:fv::diplib>"
    "$<INSTALL_INTERFACE:DIPlib::DIP>"
  PRIVATE
    fv::warnings
    fv::proto
    fv::cfitsio
    fv::hdf5
    fv::cppzmq
    fv::tomlplusplus
    fv::exprtk
    fv::ceres)
if(FV_HAVE_WCSLIB)
  target_link_libraries(fvcore PRIVATE fv::wcslib)
  target_compile_definitions(fvcore PRIVATE FV_HAVE_WCSLIB=1)
endif()

if(FV_SANITIZE)
  # Protobuf's headers lay out messages differently under AddressSanitizer
  # than the installed library, built without it, expects. So the sources
  # that include them (and the generated code) do without that one check.
  set_source_files_properties(BuildInfo.cpp remote/ProtoConvert.cpp remote/RemoteClient.cpp remote/RemoteServer.cpp
    PROPERTIES COMPILE_OPTIONS -fno-sanitize=address)
endif()

# Hidden by default, as on Windows: a missing FV_CORE_EXPORT then fails the
# Linux build too, instead of only surfacing on Windows.
set_target_properties(fvcore PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
# One plain file in the macOS bundle: no versioned name with links to it.
if(NOT FV_APP_BUNDLE)
  set_target_properties(fvcore PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})
endif()

if(NOT FV_CORE_STATIC)
  install(TARGETS fvcore EXPORT FVoyagerTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Development EXCLUDE_FROM_ALL)   # Windows' import library
else()
  # Static: FV_CORE_EXPORT must expand to nothing, in fvcore and its users;
  # nothing to install, the server holds it all.
  target_compile_definitions(fvcore PUBLIC FV_CORE_STATIC_DEFINE)
endif()
