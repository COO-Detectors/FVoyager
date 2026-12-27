# The plugin that docs/screenshots/make.py works the viewer with. Built only when
# asked for, never installed, and kept away from the plugins the viewer finds
# by itself: make.py names its folder in $FV_PLUGIN_PATH.
add_library(fvoyager_screenshots MODULE EXCLUDE_FROM_ALL Screenshots.h Screenshots.cpp screenshots.json)
set_target_properties(fvoyager_screenshots PROPERTIES
  AUTOMOC ON
  PREFIX ""
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/screenshots$<0:>"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/screenshots$<0:>")
target_link_libraries(fvoyager_screenshots PRIVATE fv::ui fv::warnings)
fv_stamp_plugin(fvoyager_screenshots)   # else the viewer refuses it
