add_executable(fvoyager
  main.cpp
  DockAreas.h
  DockAreas.cpp
  MainWindow.h
  MainWindow.cpp
  MainWindowViews.cpp
  MainWindowFiles.cpp
  MainWindowSamp.cpp
  MainWindowTiled.cpp
  RemoteController.h
  RemoteController.cpp
  ServerConnection.h
  ServerConnection.cpp
  ServerPanel.h
  ServerPanel.cpp
  ExportDataDialog.h
  ExportDataDialog.cpp
  ExportImageDialog.h
  ExportImageDialog.cpp
  Samp.h
  Samp.cpp
  SaveProfileDialog.h
  SaveProfileDialog.cpp
  AppConfig.h
  AppConfig.cpp
  CrashReports.h
  CrashReports.cpp
  SettingsDialog.h
  SettingsDialog.cpp
  Shortcuts.h
  Shortcuts.cpp
  Tiled.h
  Tiled.cpp
  TiledJson.h
  TiledJson.cpp
  TiledSource.cpp
  TiledPanel.h
  TiledPanel.cpp
  WorldDialog.h
  WorldDialog.cpp
  ImageMathPanel.h
  ImageMathPanel.cpp
  ViewArea.h
  ViewArea.cpp)

set_target_properties(fvoyager PROPERTIES AUTOMOC ON)

# A GUI program on Windows, so no console window opens with it. Started from
# a terminal it still prints there (WinConsole.cpp).
if(WIN32)
  set_target_properties(fvoyager PROPERTIES WIN32_EXECUTABLE ON)
  if(MSVC)
    # GUI programs start at WinMain by default; this one keeps main().
    target_link_options(fvoyager PRIVATE /ENTRY:mainCRTStartup)
  endif()
  # The icon Explorer shows, and the version in the file's properties.
  string(REPLACE "." "," FV_RC_VERSION "${PROJECT_VERSION}")
  configure_file(fvoyager.rc.in "${CMAKE_CURRENT_BINARY_DIR}/fvoyager.rc" @ONLY)
  target_sources(fvoyager PRIVATE WinConsole.h WinConsole.cpp "${CMAKE_CURRENT_BINARY_DIR}/fvoyager.rc")
endif()

target_link_libraries(fvoyager PRIVATE fv::ui fv::reporting fv::cli11 Qt6::Network fv::warnings)

# The window icon, built into the executable so it shows on every platform.
qt_add_resources(fvoyager "app_icons"
  PREFIX "/icons"
  BASE "${PROJECT_SOURCE_DIR}/data/icons"
  FILES
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-16.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-32.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-48.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-64.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-128.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-256.png")

# Help ▸ Licences shows the notices the packages carry.
qt_add_resources(fvoyager "app_notices" PREFIX "/" BASE "${PROJECT_SOURCE_DIR}/packaging"
  FILES "${PROJECT_SOURCE_DIR}/packaging/NOTICES.md")

install(TARGETS fvoyager RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Shipped instrument profiles, beside the executable's data (FVPlugins.cmake).
target_compile_definitions(fvoyager PRIVATE FV_PROFILE_RELATIVE_DIRS="${FV_PROFILE_RELATIVE_DIRS}"
                                            FV_APP_ID="${FV_APP_ID}")
add_custom_target(fvoyager_profiles ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/profiles" "${FV_PROFILE_BUILD_DIR}"
  COMMENT "Copying instrument profiles"
  VERBATIM)
add_dependencies(fvoyager fvoyager_profiles)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/profiles/"
  DESTINATION "${FV_PROFILE_INSTALL_DIR}"
  FILES_MATCHING PATTERN "*.toml")
