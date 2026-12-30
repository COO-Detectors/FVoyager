cmake_minimum_required(VERSION 3.15)
project(test_package LANGUAGES CXX)

find_package(z5 CONFIG REQUIRED)

add_executable(test_package test_package.cpp)
target_link_libraries(test_package PRIVATE z5::z5)
target_compile_features(test_package PRIVATE cxx_std_20)   # as FVoyager
