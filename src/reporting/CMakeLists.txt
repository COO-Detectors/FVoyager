# fvreporting: crash and error reports (docs/DESIGN.md §10, Crash reports),
# linked into the programs that send them. Without a DSN it does nothing and
# needs no Sentry library.
add_library(fvreporting STATIC
  include/fv/reporting/CrashReporter.h
  CrashReporter.cpp)
add_library(fv::reporting ALIAS fvreporting)
target_include_directories(fvreporting PUBLIC include)
target_link_libraries(fvreporting PRIVATE fv::core fv::warnings)
target_compile_definitions(fvreporting PRIVATE
  FV_HAVE_SENTRY=$<BOOL:${FV_CRASH_REPORTING}>
  FV_SENTRY_NATIVE=$<STREQUAL:${FV_SENTRY_BACKEND},native>
  FV_SENTRY_DSN_VIEWER="${FV_SENTRY_DSN_VIEWER}"
  FV_SENTRY_DSN_SERVER="${FV_SENTRY_DSN_SERVER}")
if(FV_CRASH_REPORTING)
  target_link_libraries(fvreporting PRIVATE fv::sentry)
endif()
