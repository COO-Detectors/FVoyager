# Where plugins are built and installed, and what they are built against
# (docs/DESIGN.md §7). fv_add_plugin(), which builds one, is in
# FVoyagerPlugin.cmake, as plugins outside this tree use it too. The application looks for plugins relative to its
# executable (FV_PLUGIN_RELATIVE_DIRS, '|'-separated) and in $FV_PLUGIN_PATH.

if(WIN32)
  # DLLs in plugins/ beside fvoyager.exe, so fvui.dll and the third-party DLLs
  # resolve. A multi-config generator (Visual Studio, as Conan's
  # conan-default uses) puts the executable in bin/<Config>/; without a
  # generator expression it would also append <Config> after plugins/, out
  # of the executable's reach, so name the folder per configuration here.
  get_property(fv_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(fv_multi_config)
    set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins")
  else()
    set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/plugins")
  endif()
  set(FV_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/plugins")
  set(FV_PLUGIN_RELATIVE_DIRS "plugins")
  set(FV_PLUGIN_TO_LIB ".")   # no RPATH on Windows: DLLs are found beside the executable
else()
  set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/lib/fvoyager/plugins")
  if(FV_APP_BUNDLE)
    # Where macOS wants loadable code; Qt's own plugins are beside it.
    set(FV_PLUGIN_INSTALL_DIR "${FV_APP_BUNDLE}/Contents/PlugIns/fvoyager")
  else()
    set(FV_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/fvoyager/plugins")
  endif()
  set(fv_plugin_full_dir "${FV_PLUGIN_INSTALL_DIR}")
  if(NOT IS_ABSOLUTE "${fv_plugin_full_dir}")   # an absolute LIBDIR is allowed
    set(fv_plugin_full_dir "${CMAKE_INSTALL_PREFIX}/${fv_plugin_full_dir}")
  endif()
  # From the executable's folder: the build tree, then the install tree
  # (fv_relative_dir: any GNUInstallDirs layout).
  fv_relative_dir(fv_build_rel "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "${FV_PLUGIN_BUILD_DIR}")
  fv_relative_dir(fv_install_rel "${CMAKE_INSTALL_FULL_BINDIR}" "${fv_plugin_full_dir}")
  set(FV_PLUGIN_RELATIVE_DIRS "${fv_build_rel}|${fv_install_rel}")
  # From the installed plugins back to fvcore and fvui (lib64/fvoyager/plugins -> lib64).
  fv_relative_dir(FV_PLUGIN_TO_LIB "${fv_plugin_full_dir}" "${CMAKE_INSTALL_FULL_LIBDIR}")
endif()

# Shipped instrument profiles (profiles/*.toml, docs/DESIGN.md §3): copied
# into the build tree and installed where the application finds them
# relative to its executable (FV_PROFILE_RELATIVE_DIRS, '|'-separated).
if(WIN32)
  if(fv_multi_config)
    set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/profiles")
  else()
    set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/profiles")
  endif()
  set(FV_PROFILE_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/profiles")
  set(FV_PROFILE_RELATIVE_DIRS "profiles")
else()
  set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/share/fvoyager/profiles")
  set(FV_PROFILE_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/fvoyager/profiles")
  # The build tree, then the install tree; the first that exists is used.
  fv_relative_dir(fv_build_rel "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "${FV_PROFILE_BUILD_DIR}")
  fv_relative_dir(fv_install_rel "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_DATADIR}/fvoyager/profiles")
  set(FV_PROFILE_RELATIVE_DIRS "${fv_build_rel}|${fv_install_rel}")
endif()

# What plugins are compiled against, as a short hash: every public header of
# fvcore and fvui (plugins hold their structs by value, so nearly any change
# to one breaks built plugins) and the versions of the libraries whose types
# those headers use. Qt checks its own version and, on Windows, debug against
# release. The viewer refuses a plugin with another hash (PluginManager.cpp).
# The version from git would not do: it changes with commits that leave
# plugins alone, and stays the same while headers are edited.
if(FV_BUILD_VIEWER)
  file(GLOB_RECURSE fv_plugin_headers RELATIVE "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/src/core/include/*.h" "${PROJECT_SOURCE_DIR}/src/ui/include/*.h")
  if(DIPlib_FOUND)
    set(fv_plugin_interface "DIPlib ${DIPlib_VERSION}\n")
  else()
    set(fv_plugin_interface "DIPlib ${FV_DIPLIB_GIT_TAG}\n")   # built from source
  endif()
  string(APPEND fv_plugin_interface "Qwt ${Qwt_VERSION}\n")
  foreach(header IN LISTS fv_plugin_headers)
    file(SHA256 "${PROJECT_SOURCE_DIR}/${header}" hash)
    string(APPEND fv_plugin_interface "${header} ${hash}\n")
    # An edited header reconfigures, which stamps the viewer and the plugins again.
    set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY
      CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/${header}")
  endforeach()
  string(SHA256 FV_PLUGIN_INTERFACE "${fv_plugin_interface}")
  string(SUBSTRING "${FV_PLUGIN_INTERFACE}" 0 12 FV_PLUGIN_INTERFACE)
  message(STATUS "FVoyager plugin interface ${FV_PLUGIN_INTERFACE}")
endif()

include(FVoyagerPlugin)
