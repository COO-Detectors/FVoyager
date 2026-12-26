# macOS only: completes FVoyager.app on install, so that it runs without the
# build tree, Conan or an installed Qt. The install() rules elsewhere have put
# the programs, fvcore and fvui, the plugins and the profiles in place, in
# the folders CMakeLists.txt gives GNUInstallDirs:
#
#   Contents/MacOS/              fvoyager, fvoyager-server
#   Contents/Frameworks/         fvcore, fvui and every library they need
#   Contents/PlugIns/fvoyager/   FVoyager's plugins (Qt's are beside it)
#   Contents/Resources/          icon, qt.conf, profiles, licences
#
# FVMacBundleInstall.cmake adds Qt and the libraries and signs the result:
# include this after every other install() rule.
#
# FV_MACDEPLOYQT is set by conanfile.py; otherwise macdeployqt is searched
# for next to Qt's moc.

configure_file("${PROJECT_SOURCE_DIR}/packaging/Info.plist.in" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" DESTINATION "${FV_APP_BUNDLE}/Contents")
install(FILES "${PROJECT_SOURCE_DIR}/packaging/icons/fvoyager.icns" DESTINATION "${FV_APP_BUNDLE}/Contents/Resources")

set(_fv_qt_bin_hints "")
if(TARGET Qt6::moc)
  get_target_property(_fv_moc Qt6::moc IMPORTED_LOCATION)
  if(_fv_moc)
    get_filename_component(_fv_moc_dir "${_fv_moc}" DIRECTORY)
    list(APPEND _fv_qt_bin_hints "${_fv_moc_dir}" "${_fv_moc_dir}/../bin")
  endif()
endif()
find_program(FV_MACDEPLOYQT NAMES macdeployqt6 macdeployqt
  HINTS ${_fv_qt_bin_hints}
  DOC "macdeployqt executable used to put Qt into FVoyager.app")
if(NOT FV_MACDEPLOYQT)
  message(WARNING "FVoyager: macdeployqt not found; an installed FVoyager.app will not be self-contained. "
                  "Set FV_MACDEPLOYQT, or FV_MACOS_BUNDLE=OFF to install without a bundle.")
  return()
endif()

# CONAN_RUNTIME_LIB_DIRS: the Conan packages' library folders (conan_toolchain.cmake).
install(CODE "
  set(FV_APP \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${FV_APP_BUNDLE}\")
  set(FV_LIB_DIRS \"${CONAN_RUNTIME_LIB_DIRS}\")
  set(FV_MACDEPLOYQT \"${FV_MACDEPLOYQT}\")
")
install(SCRIPT "${CMAKE_CURRENT_LIST_DIR}/FVMacBundleInstall.cmake")
