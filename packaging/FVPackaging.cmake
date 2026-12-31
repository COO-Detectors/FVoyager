# Packages made with CPack from the install tree (docs/BUILDING.md,
# "Packages"). Include this last, after every install() rule:
#
#   cmake --build --preset <preset> --target package     (or: cpack in the build folder)
#
# Default generators: NSIS (setup .exe) and ZIP (portable) on Windows,
# DragNDrop (.dmg) on macOS, TGZ on Linux; pass -G to cpack for others.
# Flatpak and conda packages are not made by CPack: they build from source
# with their own recipes beside this file, and use the same install rules.

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/README.md" "${PROJECT_SOURCE_DIR}/packaging/NOTICES.md"
  DESTINATION "${CMAKE_INSTALL_DOCDIR}")

# Licences of the libraries the packages carry: those from Conan, gathered by
# conanfile.py, and those CMake downloaded (cmake/FVFetched.cmake).
if(FV_THIRD_PARTY_LICENSES)
  install(DIRECTORY "${FV_THIRD_PARTY_LICENSES}/" DESTINATION "${CMAKE_INSTALL_DOCDIR}/third-party-licenses")
endif()
fv_write_fetched()
install(DIRECTORY "${FV_FETCHED_LICENSES}/" DESTINATION "${CMAKE_INSTALL_DOCDIR}/third-party-licenses")

# macOS: completes and signs the bundle, so after everything that goes in it.
if(FV_APP_BUNDLE)
  include(FVMacBundle)
endif()

set(CPACK_PACKAGE_NAME "FVoyager")
set(CPACK_PACKAGE_VENDOR "Dan Weatherill")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "FVoyager")
set(CPACK_PACKAGE_EXECUTABLES "fvoyager" "FVoyager")   # Start menu shortcut (NSIS)
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_STRIP_FILES ON)

if(WIN32)
  set(CPACK_GENERATOR "NSIS;ZIP")
  # The full version, so that packages of untagged commits can be told apart.
  set(CPACK_PACKAGE_FILE_NAME "FVoyager-${FV_VERSION}-windows-x86_64")
  # The full version in Windows' list of installed apps too.
  set(CPACK_PACKAGE_VERSION "${FV_VERSION}")
  set(CPACK_NSIS_DISPLAY_NAME "FVoyager")
  set(CPACK_NSIS_PACKAGE_NAME "FVoyager")
  set(CPACK_NSIS_MUI_ICON "${PROJECT_SOURCE_DIR}/packaging/icons/fvoyager.ico")
  set(CPACK_NSIS_MUI_UNIICON "${PROJECT_SOURCE_DIR}/packaging/icons/fvoyager.ico")
  set(CPACK_NSIS_INSTALLED_ICON_NAME "${CMAKE_INSTALL_BINDIR}\\\\fvoyager.exe")
  set(CPACK_NSIS_URL_INFO_ABOUT "${PROJECT_HOMEPAGE_URL}")
  set(CPACK_NSIS_HELP_LINK "${PROJECT_HOMEPAGE_URL}/issues")
  # An earlier version is removed first, so none of its DLLs are left; the
  # installer finds it by this key, the same for every version.
  set(CPACK_PACKAGE_INSTALL_REGISTRY_KEY "FVoyager")
  set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
  # Offers to add fvoyager to PATH (off unless chosen).
  set(CPACK_NSIS_MODIFY_PATH ON)
elseif(APPLE)
  set(CPACK_GENERATOR "DragNDrop")
  set(CPACK_PACKAGE_FILE_NAME "FVoyager-${FV_VERSION}-macos-arm64")
  set(CPACK_DMG_VOLUME_NAME "FVoyager")
else()
  set(CPACK_GENERATOR "TGZ")
endif()

# A source tarball (cpack --config CPackSourceConfig.cmake): the tracked
# sources, without build trees and local tool state.
set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "fvoyager-${FV_VERSION}")
set(CPACK_SOURCE_IGNORE_FILES
  "/\\\\.git/" "/build/" "/\\\\.venv/" "/\\\\.claude/" "/docs/_build/" "/__pycache__/" "\\\\.pyc$")

include(CPack)
