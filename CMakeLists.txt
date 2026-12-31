cmake_minimum_required(VERSION 3.25)

# The version comes from git tags (vX.Y.Z), as for the Python package:
# FV_VERSION is the full string (e.g. 0.1.0.post3+gabc1234), the project
# version its X.Y.Z. See cmake/FVGitVersion.cmake.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/FVGitVersion.cmake")
fv_version_from_git("${CMAKE_CURRENT_LIST_DIR}")
message(STATUS "FVoyager version ${FV_VERSION}")

project(FVoyager
  VERSION ${FV_VERSION_NUMERIC}
  DESCRIPTION "Scientific image viewer for FITS, HDF5 and live data"
  HOMEPAGE_URL "https://github.com/COO-Detectors/FVoyager"
  LANGUAGES C CXX)   # C is required by FindHDF5

# The reverse-DNS application ID: the desktop entry, icon and AppStream file
# names, the Wayland app ID and the Flatpak ID, where a hyphen has to be an
# underscore. The macOS bundle ID allows hyphens, but no underscores.
set(FV_APP_ID "io.github.coo_detectors.FVoyager")
string(REPLACE "_" "-" FV_BUNDLE_ID "${FV_APP_ID}")

# --- Global settings ---------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Keep all binaries and DLLs together so the app and tests run from the build
# tree on Windows without PATH tweaks (third-party Conan DLLs aside).
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(FV_BUILD_VIEWER "Build the viewer (fvoyager, fvui, the plugins); OFF builds fvcore and fvoyager-server only, which need Qt Core and no Qwt" ON)

# macOS: the viewer installs as an application bundle, by giving
# GNUInstallDirs the bundle's folders; everything below that works out paths
# from them (RPATHs, plugins, profiles) then fits. The build tree keeps the
# Linux layout. cmake/FVMacBundle.cmake completes the bundle.
option(FV_MACOS_BUNDLE "macOS: install the viewer as FVoyager.app (OFF: bin/, lib/ and share/, as on Linux)" ON)
set(FV_APP_BUNDLE "")
if(APPLE AND FV_MACOS_BUNDLE AND FV_BUILD_VIEWER)
  set(FV_APP_BUNDLE "FVoyager.app")
  set(CMAKE_INSTALL_BINDIR "${FV_APP_BUNDLE}/Contents/MacOS")
  set(CMAKE_INSTALL_LIBDIR "${FV_APP_BUNDLE}/Contents/Frameworks")
  set(CMAKE_INSTALL_DATADIR "${FV_APP_BUNDLE}/Contents/Resources")
  set(CMAKE_INSTALL_DOCDIR "${FV_APP_BUNDLE}/Contents/Resources/doc")
endif()
include(GNUInstallDirs)

# fv_relative_dir(<out> <from> <to>): the path from one absolute folder to
# another ("." if they are the same). Paths between install folders are
# worked out from GNUInstallDirs' full paths, not assumed to be "../lib":
# any layout then works, a BINDIR deeper than one level or an absolute
# LIBDIR (as some packagers pass) included. They stay relative, so an
# install can still be moved or installed with another --prefix.
function(fv_relative_dir out from to)
  file(RELATIVE_PATH rel "${from}" "${to}")
  string(REGEX REPLACE "/$" "" rel "${rel}")   # "../../" when <to> holds <from>
  if(rel STREQUAL "")
    set(rel ".")
  endif()
  set(${out} "${rel}" PARENT_SCOPE)
endfunction()

# Installed binaries find fvcore and fvui relative to themselves: $ORIGIN is
# ELF's name for "this file's folder", @loader_path is Mach-O's. The
# executables (BINDIR) need the way to LIBDIR, the libraries there their
# own folder.
if(APPLE)
  set(FV_RPATH_ORIGIN "@loader_path")
else()
  set(FV_RPATH_ORIGIN "$ORIGIN")
endif()
fv_relative_dir(FV_BIN_TO_LIB "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
set(CMAKE_INSTALL_RPATH "${FV_RPATH_ORIGIN}/${FV_BIN_TO_LIB}" "${FV_RPATH_ORIGIN}")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# For a self-contained fvoyager-server against static dependencies (the
# portable build: conanfile.py turns it on when Qt is static). A shared fvcore
# would then hold a second copy of the static Qt Core the server also links.
option(FV_CORE_STATIC "Build fvcore and a source-built DIPlib as static libraries (needs FV_BUILD_VIEWER=OFF)" OFF)
if(FV_CORE_STATIC AND FV_BUILD_VIEWER)
  message(FATAL_ERROR "FV_CORE_STATIC=ON needs FV_BUILD_VIEWER=OFF: the viewer's plugins link a shared fvcore.")
endif()
option(FV_BUILD_TESTS "Build FVoyager tests" ON)
option(FV_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(FV_BUILD_PLUGINS "Build the bundled plugins (cut lines, histogram)" ON)
option(FV_DEBUG_SYMBOLS "Keep debug symbols in optimised builds, for crash reports (uploaded with packaging/upload-symbols.py)" OFF)
option(FV_BUILD_DOCS "Add a 'docs' target that builds the manual with Sphinx" OFF)

include(FVCompilerOptions)
include(FVDependencies)
include(FVSentry)
include(FVProtobuf)
include(FVPlugins)

# --- Targets -----------------------------------------------------------------

add_subdirectory(proto)
add_subdirectory(src/core)
add_subdirectory(src/reporting)
add_subdirectory(src/server)
if(FV_BUILD_VIEWER)
  add_subdirectory(src/ui)
  add_subdirectory(src/app)
  add_subdirectory(data)
  if(FV_BUILD_PLUGINS)
    add_subdirectory(plugins)
  endif()

  # What plugins built elsewhere need: headers and a CMake package.
  include(FVSdk)

  # Windows: copy Qt and the other DLLs next to fvoyager.exe (after the app and plugin targets exist).
  include(FVDeployQt)
endif()

# Packages (CPack), after every install() rule; packaging/ holds the
# packaging files (CPack setup, AppStream template, package recipes).
include("${PROJECT_SOURCE_DIR}/packaging/FVPackaging.cmake")

if(FV_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# Only built when asked for: the helper that makes the manual's screenshots.
if(FV_BUILD_VIEWER)
  add_subdirectory(docs/screenshots)
endif()

# The manual (docs/): `cmake --build <dir> --target docs` writes <dir>/docs/html.
# Needs the tools in docs/requirements.txt; doxygen (optional) adds the C++ API.
if(FV_BUILD_DOCS)
  find_program(FV_SPHINX_BUILD sphinx-build REQUIRED)
  add_custom_target(docs
    COMMAND "${FV_SPHINX_BUILD}" -b html "${CMAKE_SOURCE_DIR}/docs" "${CMAKE_BINARY_DIR}/docs/html"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/docs"
    COMMENT "Building the manual in ${CMAKE_BINARY_DIR}/docs/html"
    VERBATIM)
endif()
