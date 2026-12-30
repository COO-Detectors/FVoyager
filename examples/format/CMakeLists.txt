# A file format added to FVoyager from outside its own tree: a copy of this
# folder is a good start for one (docs/developer/format-plugins.md).
#
#   cmake -S . -B build -DCMAKE_PREFIX_PATH=<where FVoyager is installed>
#   cmake --build build
#   FV_PLUGIN_PATH=$PWD/build/plugins fvoyager picture.pgm
cmake_minimum_required(VERSION 3.25)
project(FVoyagerExampleFormat LANGUAGES CXX)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(FVoyager REQUIRED)

fv_add_format_plugin(pgm SOURCES PgmFormat.h PgmFormat.cpp pgm.json)
