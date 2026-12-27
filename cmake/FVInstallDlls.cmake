# Install script (Windows; FVDeployQt.cmake runs it): copies into FV_BIN_DIR
# the DLLs that the programs, plugins and DLLs there need and that are not
# part of Windows, from FV_DLL_DIRS (the Conan packages), until none is
# missing. Fails if one is not found anywhere.
#
# Not install(RUNTIME_DEPENDENCY_SET): that looks in System32 before the
# Conan packages, where the build machine may have a DLL of the same name
# which a user's Windows lacks.

cmake_policy(VERSION 3.25)

file(GLOB_RECURSE pending "${FV_BIN_DIR}/*.exe" "${FV_BIN_DIR}/*.dll")
list(LENGTH pending count)
message(STATUS "Finding the DLLs that ${count} programs and libraries in ${FV_BIN_DIR} need")

while(pending)
  list(POP_FRONT pending file)
  execute_process(COMMAND "${FV_DUMPBIN}" /nologo /dependents "${file}"
    OUTPUT_VARIABLE text RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "dumpbin failed on ${file}: ${text}")
  endif()
  string(REGEX MATCHALL "\n    [^ \r\n]+\\.[dD][lL][lL]" names "${text}")
  foreach(name IN LISTS names)
    string(STRIP "${name}" name)
    string(TOLOWER "${name}" lower)
    if(lower MATCHES "^(api|ext)-ms-" OR EXISTS "${FV_BIN_DIR}/${name}")
      continue()
    endif()
    set(found "")
    foreach(dir IN LISTS FV_DLL_DIRS)
      if(IS_ABSOLUTE "${dir}" AND EXISTS "${dir}/${name}")
        set(found "${dir}/${name}")
        break()
      endif()
    endforeach()
    if(found)
      message(STATUS "Installing: ${FV_BIN_DIR}/${name}")
      file(COPY "${found}" DESTINATION "${FV_BIN_DIR}")
      list(APPEND pending "${FV_BIN_DIR}/${name}")
    elseif(lower MATCHES "^(msvcp|vcruntime|vcomp|concrt)140(_[a-z0-9_]+)?\\.dll$")
      # In System32 on a build machine, but not on every user's.
      message(FATAL_ERROR "${file} needs ${name}, which InstallRequiredSystemLibraries did not install")
    elseif(NOT EXISTS "$ENV{SystemRoot}/System32/${name}")
      message(FATAL_ERROR "${file} needs ${name}, which is neither in the Conan packages nor part of Windows")
    endif()
  endforeach()
endwhile()
