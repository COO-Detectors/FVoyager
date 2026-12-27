# fvoyager-server: the headless server (docs/DESIGN.md §8). fvcore only:
# no display, no Qt GUI modules.
add_executable(fvoyager-server main.cpp)
target_link_libraries(fvoyager-server PRIVATE fv::core fv::reporting fv::cli11 fv::warnings)
# Shipped instrument profiles, installed with the viewer (FVPlugins.cmake).
target_compile_definitions(fvoyager-server PRIVATE FV_PROFILE_RELATIVE_DIRS="${FV_PROFILE_RELATIVE_DIRS}")
install(TARGETS fvoyager-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
