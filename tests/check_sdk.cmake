# The plugin SDK as someone else gets it (docs/developer/plugins.md): installs
# this build in an empty folder, builds examples/plugin against that with
# find_package(FVoyager), and has the installed viewer load it. Also compiles
# tools/plugin_surface.h, so that every header plugins may rely on is there.
# Then the same for a file format, examples/format, which the installed viewer
# and server both load.
#
#   cmake -D SOURCE=... -D BUILD=... -D WORK=... -D CONFIG=... -D BINDIR=...
#         -D CXX=... -D GENERATOR=... [-D PLATFORM=...] [-D TOOLCHAIN=...]
#         [-D PREFIX_PATH=...] -P check_sdk.cmake
function(run what)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "${what} failed (${result}):\n${output}")
  endif()
  set(output "${output}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${WORK}")
# Not the plugins of whoever runs this (Windows takes no notice of it).
set(ENV{XDG_DATA_HOME} "${WORK}/data")
set(prefix "${WORK}/installed")

# A plain install has no SDK in it: the packages are made from one.
run("Installing" "${CMAKE_COMMAND}" --install "${BUILD}" --config "${CONFIG}" --prefix "${prefix}")
file(GLOB_RECURSE extra "${prefix}/PluginHost.h" "${prefix}/FVoyagerConfig.cmake")
if(extra)
  message(FATAL_ERROR "A plain install holds parts of the SDK: ${extra}")
endif()
run("Installing the SDK"
  "${CMAKE_COMMAND}" --install "${BUILD}" --config "${CONFIG}" --prefix "${prefix}" --component Development)
file(GLOB_RECURSE extra "${prefix}/PluginHost.h" "${prefix}/FVoyagerConfig.cmake")
list(LENGTH extra count)
if(NOT count EQUAL 2)   # so that the check above looks for the right files
  message(FATAL_ERROR "The SDK's files are not where they were looked for: ${extra}")
endif()

# Away from the source tree, so that nothing is found there by accident.
file(COPY "${SOURCE}/examples/plugin" "${SOURCE}/examples/format" DESTINATION "${WORK}")
file(COPY "${SOURCE}/tools/plugin_surface.h" DESTINATION "${WORK}/plugin")
file(APPEND "${WORK}/plugin/CMakeLists.txt" [[

add_library(surface OBJECT surface.cpp)
target_link_libraries(surface PRIVATE fv::ui)
]])
file(WRITE "${WORK}/plugin/surface.cpp" "#include \"plugin_surface.h\"\n")

# A file for cmake -C: lists would not survive as arguments.
file(WRITE "${WORK}/cache.cmake" "
set(CMAKE_BUILD_TYPE [[${CONFIG}]] CACHE STRING \"\")
set(CMAKE_PREFIX_PATH [[${prefix};${PREFIX_PATH}]] CACHE STRING \"\")
")
set(options "")
if(NOT GENERATOR MATCHES "Visual Studio")   # which picks its own
  list(APPEND options "-DCMAKE_CXX_COMPILER=${CXX}")
endif()
if(TOOLCHAIN)
  list(APPEND options --toolchain "${TOOLCHAIN}")
endif()
if(PLATFORM)
  list(APPEND options -A "${PLATFORM}")
endif()
run("Configuring the example plugin"
  "${CMAKE_COMMAND}" -C "${WORK}/cache.cmake" -S "${WORK}/plugin" -B "${WORK}/build" -G "${GENERATOR}" ${options})
run("Building the example plugin" "${CMAKE_COMMAND}" --build "${WORK}/build" --config "${CONFIG}")

# Loaded from its build folder; and once installed, for the user alone or with
# the viewer, without being told where.
set(viewer "${prefix}/${BINDIR}/fvoyager")
set(plugins "${WORK}/build/plugins")
if(EXISTS "${plugins}/${CONFIG}")   # Visual Studio
  string(APPEND plugins "/${CONFIG}")
endif()
run("Loading the example plugin" "${CMAKE_COMMAND}" -E env "FV_PLUGIN_PATH=${plugins}" "${viewer}" --list-plugins)
if(NOT output MATCHES "loaded example ")
  message(FATAL_ERROR "The viewer did not load the example plugin:\n${output}")
endif()
if(NOT CMAKE_HOST_WIN32)   # there it would go to the real folder of whoever runs this
  run("Configuring the example plugin for the user"
    "${CMAKE_COMMAND}" -DFV_PLUGIN_FOR_USER=ON "${WORK}/build")
  run("Installing the example plugin for the user"
    "${CMAKE_COMMAND}" --install "${WORK}/build" --config "${CONFIG}" --prefix "${WORK}/unused")
  run("Loading the user's example plugin"
    "${CMAKE_COMMAND}" -E env --unset=FV_PLUGIN_PATH "${viewer}" --list-plugins)
  if(NOT output MATCHES "loaded example [^\n]*/data/FVoyager/FVoyager/plugins/")
    message(FATAL_ERROR "The viewer did not find the user's example plugin:\n${output}")
  endif()
  file(REMOVE_RECURSE "${WORK}/data")
  run("Configuring the example plugin" "${CMAKE_COMMAND}" -DFV_PLUGIN_FOR_USER=OFF "${WORK}/build")
endif()
run("Installing the example plugin"
  "${CMAKE_COMMAND}" --install "${WORK}/build" --config "${CONFIG}" --prefix "${prefix}")
run("Loading the installed example plugin"
  "${CMAKE_COMMAND}" -E env --unset=FV_PLUGIN_PATH "${viewer}" --list-plugins)
if(NOT output MATCHES "loaded example ")
  message(FATAL_ERROR "The viewer did not find the installed example plugin:\n${output}")
endif()
message(STATUS "${output}")

run("Configuring the example format"
  "${CMAKE_COMMAND}" -C "${WORK}/cache.cmake" -S "${WORK}/format" -B "${WORK}/build-format" -G "${GENERATOR}" ${options})
run("Building the example format" "${CMAKE_COMMAND}" --build "${WORK}/build-format" --config "${CONFIG}")
set(plugins "${WORK}/build-format/plugins")
if(EXISTS "${plugins}/${CONFIG}")   # Visual Studio
  string(APPEND plugins "/${CONFIG}")
endif()
foreach(program fvoyager fvoyager-server)
  run("Loading the example format in ${program}"
    "${CMAKE_COMMAND}" -E env "FV_PLUGIN_PATH=${plugins}" "${prefix}/${BINDIR}/${program}" --list-plugins)
  if(NOT output MATCHES "loaded pgm ")
    message(FATAL_ERROR "${program} did not load the example format:\n${output}")
  endif()
endforeach()
run("Installing the example format"
  "${CMAKE_COMMAND}" --install "${WORK}/build-format" --config "${CONFIG}" --prefix "${prefix}")
foreach(program fvoyager fvoyager-server)
  run("Loading the installed example format in ${program}"
    "${CMAKE_COMMAND}" -E env --unset=FV_PLUGIN_PATH "${prefix}/${BINDIR}/${program}" --list-plugins)
  if(NOT output MATCHES "loaded pgm ")
    message(FATAL_ERROR "${program} did not find the installed example format:\n${output}")
  endif()
endforeach()
message(STATUS "${output}")
