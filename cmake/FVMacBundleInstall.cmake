# Install script (macOS; FVMacBundle.cmake runs it): makes the bundle FV_APP
# self-contained and signs it.
#
# macdeployqt alone is not enough: it finds "@rpath" libraries only in Qt's
# own folder, and quietly skips the rest, while Conan has every library in a
# folder of its own. So fv_add_libraries() copies those from FV_LIB_DIRS:
# first all but Qt, which macdeployqt must bring in itself or it leaves out
# Qt's plugins; and again after it, for what Qt and its plugins need.

cmake_policy(VERSION 3.25)

function(fv_run)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE text ERROR_VARIABLE text)
  if(NOT rc EQUAL 0)
    list(JOIN ARGN " " command)
    message(FATAL_ERROR "${command} failed (${rc}):\n${text}")
  endif()
endfunction()

# Every program, library and plugin in the bundle.
function(fv_binaries out)
  file(GLOB programs "${FV_APP}/Contents/MacOS/*")
  file(GLOB_RECURSE libraries "${FV_APP}/Contents/Frameworks/*.dylib"
    "${FV_APP}/Contents/PlugIns/*.dylib" "${FV_APP}/Contents/PlugIns/*.so")
  set(${out} ${libraries} ${programs} PARENT_SCOPE)
endfunction()

# fv_add_libraries([SKIP <regex>]): copies the libraries that the bundle's
# binaries need, and those they need in turn, into Contents/Frameworks, and
# makes every reference to them "@rpath/<name>".
function(fv_add_libraries)
  cmake_parse_arguments(ARG "" "SKIP" "" ${ARGN})
  set(frameworks "${FV_APP}/Contents/Frameworks")
  fv_binaries(pending)
  while(pending)
    list(POP_FRONT pending file)
    get_filename_component(own_name "${file}" NAME)
    execute_process(COMMAND otool -L "${file}" OUTPUT_VARIABLE text COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "\n\t[^\n]+ \\(compatibility" lines "${text}")
    foreach(line IN LISTS lines)
      string(REGEX REPLACE "^\n\t(.+) \\(compatibility$" "\\1" reference "${line}")
      get_filename_component(name "${reference}" NAME)
      # The system's, or a library's own name, which otool lists as well.
      if(reference MATCHES "^(/usr/lib/|/System/)" OR name STREQUAL own_name)
        continue()
      endif()
      if(ARG_SKIP AND name MATCHES "${ARG_SKIP}")
        continue()
      endif()
      if(NOT EXISTS "${frameworks}/${name}")
        set(found "")
        foreach(dir IN LISTS FV_LIB_DIRS)
          if(IS_ABSOLUTE "${dir}" AND EXISTS "${dir}/${name}")
            file(REAL_PATH "${dir}/${name}" found)
            break()
          endif()
        endforeach()
        if(NOT found)
          message(FATAL_ERROR "${file} needs ${reference}, which is not in the Conan packages")
        endif()
        message(STATUS "Installing: ${frameworks}/${name}")
        file(COPY_FILE "${found}" "${frameworks}/${name}")
        file(CHMOD "${frameworks}/${name}" PERMISSIONS
          OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
        fv_run(install_name_tool -id "@rpath/${name}" "${frameworks}/${name}")
        list(APPEND pending "${frameworks}/${name}")
      endif()
      # macdeployqt refers to some by "@loader_path/...", which is fine too.
      if(NOT reference MATCHES "^@")
        fv_run(install_name_tool -change "${reference}" "@rpath/${name}" "${file}")
      endif()
    endforeach()
  endwhile()
endfunction()

message(STATUS "Completing ${FV_APP}")
fv_add_libraries(SKIP "^libQt6")

# Qt's libraries and plugins. fvoyager-server is a second program, which
# macdeployqt does not look at unless told.
execute_process(COMMAND "${FV_MACDEPLOYQT}" "${FV_APP}" -verbose=1 -no-strip -no-codesign
    "-executable=${FV_APP}/Contents/MacOS/fvoyager-server"
  RESULT_VARIABLE rc)
# It reports most problems without failing, so look for what it was for.
if(NOT rc EQUAL 0 OR NOT EXISTS "${FV_APP}/Contents/PlugIns/platforms/libqcocoa.dylib")
  message(FATAL_ERROR "macdeployqt (${rc}) did not put Qt's plugins into ${FV_APP}")
endif()
fv_add_libraries()

# Where Qt looks for its plugins, relative to Contents/; macdeployqt no longer
# writes this file.
file(WRITE "${FV_APP}/Contents/Resources/qt.conf" "[Paths]\nPlugins = PlugIns\n")

# Folders of the build machine that libraries would be searched for in. What
# is left is relative; the programs' own path to Frameworks serves them all.
fv_binaries(binaries)
foreach(file IN LISTS binaries)
  execute_process(COMMAND otool -l "${file}" OUTPUT_VARIABLE text COMMAND_ERROR_IS_FATAL ANY)
  string(REGEX MATCHALL "cmd LC_RPATH\n[^\n]*\n *path /[^\n]+ \\(offset" lines "${text}")
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "^.*\n *path (/.+) \\(offset$" "\\1" rpath "${line}")
    fv_run(install_name_tool -delete_rpath "${rpath}" "${file}")
  endforeach()
endforeach()

# Ad-hoc signatures ("-"): Apple silicon runs nothing unsigned, and the edits
# above broke those the linker made. Each binary first, then the bundle,
# whose signature covers them and the main program.
message(STATUS "Signing ${FV_APP} (ad hoc)")
list(REMOVE_ITEM binaries "${FV_APP}/Contents/MacOS/fvoyager")   # signed as the bundle
foreach(file IN LISTS binaries)
  fv_run(codesign --force --sign - "${file}")
endforeach()
fv_run(codesign --force --sign - "${FV_APP}")
