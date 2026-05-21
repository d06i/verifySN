cmake_minimum_required(VERSION 3.20)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_BUILD_TYPE Release)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_CXX_FLAGS "-O3 -s")
elseif(MSVC)
    set(CMAKE_CXX_FLAGS "/O2")
endif()

project(verifySN)

add_executable(verifySN verifysn.cpp "ui.hpp" "xxh64.hpp" "rang.hpp")