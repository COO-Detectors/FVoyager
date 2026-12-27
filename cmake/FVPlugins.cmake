# Where plugins are built and installed, and fv_add_plugin() to build one
# (docs/DESIGN.md §7). The application looks for plugins relative to its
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

# fv_stamp_plugin(<target> [VERSION <version>] [INTERFACE <hash>])
# Writes what the plugin is built against into its Qt metadata, beside its
# JSON file, where the viewer reads it before loading the code. The defaults
# are this build's; the tests pass others.
function(fv_stamp_plugin target)
  cmake_parse_arguments(ARG "" "VERSION;INTERFACE" "" ${ARGN})
  if(NOT ARG_VERSION)
    set(ARG_VERSION "${FV_VERSION}")
  endif()
  if(NOT ARG_INTERFACE)
    set(ARG_INTERFACE "${FV_PLUGIN_INTERFACE}")
  endif()
  set_property(TARGET ${target} APPEND PROPERTY AUTOMOC_MOC_OPTIONS
    "-MfvoyagerVersion=${ARG_VERSION}" "-MfvoyagerInterface=${ARG_INTERFACE}")
  # Changed options alone do not run moc again (seen with Ninja and CMake 4.5,
  # which also takes AUTOGEN_TARGET_DEPENDS as order-only), and the plugin
  # would keep its old stamp. Without its timestamp AUTOMOC runs, and sees them.
  set(stamp_file "${CMAKE_CURRENT_BINARY_DIR}/${target}.stamp")
  set(stamp "${ARG_VERSION} ${ARG_INTERFACE}")
  set(old "")
  if(EXISTS "${stamp_file}")
    file(READ "${stamp_file}" old)
  endif()
  if(NOT old STREQUAL stamp)
    file(GLOB timestamps "${CMAKE_CURRENT_BINARY_DIR}/${target}_autogen/timestamp*")
    if(timestamps)
      file(REMOVE ${timestamps})
    endif()
    file(WRITE "${stamp_file}" "${stamp}")
  endif()
endfunction()

# fv_add_plugin(<name> SOURCES <files...> [LIBRARIES <targets...>])
# Builds a plugin library linked to fv::ui and stamped for this build. The sources must include the
# class with Q_PLUGIN_METADATA and its JSON file.
function(fv_add_plugin name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LIBRARIES" ${ARGN})
  set(target "fvplugin_${name}")
  add_library(${target} MODULE ${ARG_SOURCES})
  set_target_properties(${target} PROPERTIES
    AUTOMOC ON
    OUTPUT_NAME "fv_${name}"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${FV_PLUGIN_BUILD_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${FV_PLUGIN_BUILD_DIR}"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "${FV_RPATH_ORIGIN}/${FV_PLUGIN_TO_LIB}")
  target_link_libraries(${target} PRIVATE fv::ui fv::warnings ${ARG_LIBRARIES})
  fv_stamp_plugin(${target})
  install(TARGETS ${target}
    LIBRARY DESTINATION "${FV_PLUGIN_INSTALL_DIR}"
    RUNTIME DESTINATION "${FV_PLUGIN_INSTALL_DIR}")
  set_property(GLOBAL APPEND PROPERTY FV_PLUGIN_TARGETS ${target})
endfunction()
