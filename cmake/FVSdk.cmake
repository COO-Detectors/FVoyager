# The plugin SDK: what a plugin built outside this tree needs, found with
# find_package(FVoyager) (docs/developer/plugins.md). A component of its own
# that a plain install, and so every package, leaves out:
#
#   cmake --install <build dir> --prefix <prefix>
#   cmake --install <build dir> --prefix <prefix> --component Development
#
# Not for the macOS bundle, which is sealed by its signature and has no
# place for headers: there, configure with FV_MACOS_BUNDLE=OFF.
if(FV_APP_BUNDLE)
  return()
endif()

include(CMakePackageConfigHelpers)

set(fv_sdk_include "${CMAKE_INSTALL_INCLUDEDIR}/fvoyager")
set(fv_sdk_cmake "${CMAKE_INSTALL_LIBDIR}/cmake/FVoyager")

# Every public header but ConfigCli.h, which is for our programs and needs
# CLI11. Which of them keep their promises between versions is another
# matter: tools/plugin_surface.h.
install(DIRECTORY
    "${PROJECT_SOURCE_DIR}/src/core/include/" "${PROJECT_BINARY_DIR}/src/core/include/"
    "${PROJECT_SOURCE_DIR}/src/ui/include/" "${PROJECT_BINARY_DIR}/src/ui/include/"
  DESTINATION "${fv_sdk_include}"
  COMPONENT Development EXCLUDE_FROM_ALL
  FILES_MATCHING PATTERN "*.h"
  PATTERN "ConfigCli.h" EXCLUDE)

# Targets with the names used in this tree: fv::core and fv::ui.
set_target_properties(fvcore PROPERTIES EXPORT_NAME core)
set_target_properties(fvui PROPERTIES EXPORT_NAME ui)
install(EXPORT FVoyagerTargets
  NAMESPACE fv::
  DESTINATION "${fv_sdk_cmake}"
  COMPONENT Development EXCLUDE_FROM_ALL)

if(DIPlib_FOUND)
  set(FV_SDK_DIPLIB_VERSION "${DIPlib_VERSION}")
else()
  set(FV_SDK_DIPLIB_VERSION "${FV_DIPLIB_GIT_TAG}")   # built from source
endif()
configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/FVoyagerConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/sdk/FVoyagerConfig.cmake"
  INSTALL_DESTINATION "${fv_sdk_cmake}")

# As promised in docs/DESIGN.md §7: a plugin's source for one version builds
# with every later one of the same major version, but before 1.0 anything
# may change.
if(PROJECT_VERSION_MAJOR EQUAL 0)
  set(compatibility SameMinorVersion)
else()
  set(compatibility SameMajorVersion)
endif()
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/sdk/FVoyagerConfigVersion.cmake"
  VERSION "${PROJECT_VERSION}" COMPATIBILITY ${compatibility})

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/sdk/FVoyagerConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/sdk/FVoyagerConfigVersion.cmake"
    "${CMAKE_CURRENT_LIST_DIR}/FVoyagerPlugin.cmake"
    "${CMAKE_CURRENT_LIST_DIR}/FindQwt.cmake"
  DESTINATION "${fv_sdk_cmake}"
  COMPONENT Development EXCLUDE_FROM_ALL)
