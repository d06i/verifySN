cmake_minimum_required(VERSION 3.20)

set(CMAKE_CXX_STANDARD 20)

project(verifySN)

add_executable(verifySN verifysn.cpp "ui.hpp" "deps/xxhash.h" "deps/rang.hpp" "deps/BS_thread_pool.hpp")

target_include_directories(verifySN PRIVATE deps)