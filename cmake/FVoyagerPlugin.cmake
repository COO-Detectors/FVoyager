# fv_add_plugin(), fv_add_format_plugin() and fv_stamp_plugin(), for the bundled plugins
# (cmake/FVPlugins.cmake) and, installed with the CMake package, for plugins
# built elsewhere (docs/developer/plugins.md). Needs, from either:
#
#   fv::ui, fv::core        the libraries plugins and format plugins link
#   FV_VERSION              the version plugins are built for
#   FV_PLUGIN_INTERFACE     what they are built against, as a hash
#   FV_FORMAT_INTERFACE     the same for format plugins
#   FV_PLUGIN_BUILD_DIR     where built plugins go
#   FV_PLUGIN_INSTALL_DIR   where they are installed

# fv_stamp_plugin(<target> [VERSION <version>] [INTERFACE <hash>])
# Writes what the plugin is built against into its Qt metadata, beside its
# JSON file, where the viewer reads it before loading the code. The defaults
# are this FVoyager's; its tests pass others.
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

# What fv_add_plugin() and fv_add_format_plugin() share: the target, and
# where it is built and installed (`subfolder`: "" or "/formats").
function(_fv_add_plugin_library target output library subfolder)
  add_library(${target} MODULE ${ARGN})
  set(build_dir "${FV_PLUGIN_BUILD_DIR}")
  get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(subfolder AND multi_config AND NOT build_dir MATCHES "\\$<")
    # CMake would add the configuration's folder after "formats", where
    # nobody looks: put it before.
    string(APPEND build_dir "/$<CONFIG>")
  endif()
  set_target_properties(${target} PROPERTIES
    AUTOMOC ON
    OUTPUT_NAME "${output}"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${build_dir}${subfolder}"
    RUNTIME_OUTPUT_DIRECTORY "${build_dir}${subfolder}"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  target_link_libraries(${target} PRIVATE ${library})
  install(TARGETS ${target}
    LIBRARY DESTINATION "${FV_PLUGIN_INSTALL_DIR}${subfolder}"
    RUNTIME DESTINATION "${FV_PLUGIN_INSTALL_DIR}${subfolder}")
  # Bundled plugins only: this tree's warnings, the way to fvcore and fvui
  # once installed, and the list that is deployed. The viewer has both
  # libraries loaded already when it loads a plugin from elsewhere.
  if(TARGET fv::warnings)
    set(up "")
    if(subfolder)
      set(up "../")
    endif()
    target_link_libraries(${target} PRIVATE fv::warnings)
    set_target_properties(${target} PROPERTIES INSTALL_RPATH "${FV_RPATH_ORIGIN}/${up}${FV_PLUGIN_TO_LIB}")
    set_property(GLOBAL APPEND PROPERTY FV_PLUGIN_TARGETS ${target})
  endif()
endfunction()

# fv_add_plugin(<name> SOURCES <files...> [LIBRARIES <targets...>])
# Builds a plugin library linked to fv::ui and stamped for this FVoyager. The
# sources must include the class with Q_PLUGIN_METADATA and its JSON file.
# The target is fvplugin_<name>.
function(fv_add_plugin name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LIBRARIES" ${ARGN})
  set(target "fvplugin_${name}")
  _fv_add_plugin_library(${target} "fv_${name}" fv::ui "" ${ARG_SOURCES})
  target_link_libraries(${target} PRIVATE ${ARG_LIBRARIES})
  fv_stamp_plugin(${target})
endfunction()

# fv_add_format_plugin(<name> SOURCES <files...> [LIBRARIES <targets...>])
# The same for a file format (fv::io::FormatPlugin), which links fv::core
# only, as fvoyager-server loads it too, and goes in the folder "formats".
# The target is fvformat_<name>.
function(fv_add_format_plugin name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LIBRARIES" ${ARGN})
  set(target "fvformat_${name}")
  _fv_add_plugin_library(${target} "fvformat_${name}" fv::core "/formats" ${ARG_SOURCES})
  target_link_libraries(${target} PRIVATE ${ARG_LIBRARIES})
  fv_stamp_plugin(${target} INTERFACE "${FV_FORMAT_INTERFACE}")
endfunction()
