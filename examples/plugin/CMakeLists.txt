# A plugin built outside FVoyager's own tree: a copy of this folder is a
# good start for one (docs/developer/plugins.md).
#
#   cmake -S . -B build -DCMAKE_PREFIX_PATH=<where FVoyager is installed>
#   cmake --build build
#   FV_PLUGIN_PATH=$PWD/build/plugins fvoyager --list-plugins
cmake_minimum_required(VERSION 3.25)
project(FVoyagerExamplePlugin LANGUAGES CXX)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(FVoyager REQUIRED)

fv_add_plugin(example SOURCES ExamplePlugin.h ExamplePlugin.cpp example.json)
