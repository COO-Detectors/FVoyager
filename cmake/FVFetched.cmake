# What the build downloads itself (FetchContent) ends up in the packages, so
# it has to be in their SBOMs and its licence beside them
# (packaging/sbom.py, packaging/FVPackaging.cmake).
#
#   fv_fetched(<name> VERSION <version> URL <url> LICENSE <file> [SHA256 <hash>] [IF_IN_BUILD])
#       after FetchContent_MakeAvailable; <name> as in packaging/sbom-components.json.
#       IF_IN_BUILD: only if the licence is in FetchContent's folder. For what
#       is looked for first, and not downloaded again once its path is cached.
#   fv_write_fetched()
#       writes them all to fetched-libraries.json in the build folder

set(FV_FETCHED_LICENSES "${CMAKE_BINARY_DIR}/fetched-licenses")
file(REMOVE_RECURSE "${FV_FETCHED_LICENSES}")
file(MAKE_DIRECTORY "${FV_FETCHED_LICENSES}")
set_property(GLOBAL PROPERTY FV_FETCHED "")

function(fv_fetched name)
  cmake_parse_arguments(ARG "IF_IN_BUILD" "VERSION;URL;LICENSE;SHA256" "" ${ARGN})
  cmake_path(IS_PREFIX FETCHCONTENT_BASE_DIR "${ARG_LICENSE}" NORMALIZE in_build)
  if(ARG_IF_IN_BUILD AND NOT in_build)
    return()
  endif()
  file(COPY "${ARG_LICENSE}" DESTINATION "${FV_FETCHED_LICENSES}/${name}")

  string(REGEX REPLACE "^v" "" version "${ARG_VERSION}")
  set(entry "{\"name\": \"${name}\", \"version\": \"${version}\", \"url\": \"${ARG_URL}\"")
  if(ARG_SHA256)
    string(APPEND entry ", \"sha256\": \"${ARG_SHA256}\"")
  endif()
  get_filename_component(source "${ARG_LICENSE}" DIRECTORY)
  if(EXISTS "${source}/.git")
    execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${source}"
      OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(commit)
      string(APPEND entry ", \"commit\": \"${commit}\"")
    endif()
  endif()
  set_property(GLOBAL APPEND PROPERTY FV_FETCHED "${entry}}")
endfunction()

function(fv_write_fetched)
  get_property(entries GLOBAL PROPERTY FV_FETCHED)
  list(JOIN entries ",\n " text)
  file(WRITE "${CMAKE_BINARY_DIR}/fetched-libraries.json" "[${text}]\n")
endfunction()
