# Crash reports through sentry.io (docs/DESIGN.md §10, Crash reports).
#
# A program sends them only if its build was given the DSN of a Sentry
# project (the address reports go to; not a secret, but whoever has it can
# send reports there). The released packages are given FVoyager's own; a
# build from source has none, needs no Sentry library, and sends nothing.

set(FV_SENTRY_DSN_VIEWER "" CACHE STRING "Sentry project (DSN) for the viewer's crash reports; empty: none are sent")
set(FV_SENTRY_DSN_SERVER "" CACHE STRING "Sentry project (DSN) for fvoyager-server's crash reports; empty: none are sent")

if(FV_SENTRY_DSN_VIEWER OR FV_SENTRY_DSN_SERVER)
  set(FV_CRASH_REPORTING ON)
else()
  set(FV_CRASH_REPORTING OFF)
  return()
endif()

# How a crash is caught:
#   native - by a helper program (sentry-crash) installed beside FVoyager's:
#            reports every thread's stack, at once. In Flatpak, where the
#            helper may not read the viewer's memory, the crashing thread's.
#   inproc - in the crashed program itself: the crashing thread's stack, sent
#            at the next start. No helper, so the portable server stays one file.
if(FV_CORE_STATIC)
  set(_fv_sentry_backend inproc)
else()
  set(_fv_sentry_backend native)
endif()
set(FV_SENTRY_BACKEND ${_fv_sentry_backend} CACHE STRING "How crashes are caught: native or inproc")
set_property(CACHE FV_SENTRY_BACKEND PROPERTY STRINGS native inproc)
if(NOT FV_SENTRY_BACKEND MATCHES "^(native|inproc)$")
  message(FATAL_ERROR "FV_SENTRY_BACKEND must be native or inproc (got '${FV_SENTRY_BACKEND}')")
endif()

# Built from source on every platform: a small C library that few
# distributions package. The release archive, as it holds the submodules.
set(FV_SENTRY_VERSION 0.17.8)
set(FV_SENTRY_SHA256 3040e052b657edbb69401b00b21b31d381d7fbfce33576bd22f3e32f58d89401)

set(SENTRY_BACKEND ${FV_SENTRY_BACKEND} CACHE STRING "" FORCE)
if(FV_CORE_STATIC)
  # The portable server uses the host's libcurl, if it has one, and starts
  # without it too: only curl's headers are needed to build.
  set(SENTRY_LINK_CURL OFF CACHE STRING "" FORCE)
endif()
set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SENTRY_INTEGRATION_QT OFF CACHE BOOL "" FORCE)   # it would send Qt's log, which names files

FetchContent_Declare(sentry
  URL https://github.com/getsentry/sentry-native/releases/download/${FV_SENTRY_VERSION}/sentry-native.zip
  URL_HASH SHA256=${FV_SENTRY_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
FetchContent_MakeAvailable(sentry)
fv_fetched(sentry-native VERSION ${FV_SENTRY_VERSION} SHA256 ${FV_SENTRY_SHA256}
  URL https://github.com/getsentry/sentry-native/releases/download/${FV_SENTRY_VERSION}/sentry-native.zip
  LICENSE "${sentry_SOURCE_DIR}/LICENSE")

add_library(fv_dep_sentry INTERFACE)
target_link_libraries(fv_dep_sentry INTERFACE sentry)
add_library(fv::sentry ALIAS fv_dep_sentry)
message(STATUS "FVoyager: crash reports with Sentry ${FV_SENTRY_VERSION} (${FV_SENTRY_BACKEND})")
