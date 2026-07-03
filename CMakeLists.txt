cmake_minimum_required(VERSION 3.20)

set(CMAKE_CXX_STANDARD 20)

project(verifySN)

add_executable(verifySN verifysn.cpp "ui.hpp" "deps/xxh64.hpp" "deps/rang.hpp")

target_include_directories(verifySN PRIVATE deps)