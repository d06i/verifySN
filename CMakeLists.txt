cmake_minimum_required(VERSION 3.20)

set(CMAKE_CXX_STANDARD 20)

project(verifySN)

add_executable(verifySN verifysn.cpp "ui.hpp" "deps/xxhash.h" "deps/rang.hpp" "deps/BS_thread_pool.hpp")

target_include_directories(verifySN SYSTEM PRIVATE deps)

if(MSVC)
    target_compile_options(verifySN PRIVATE /W4 $<$<CONFIG:Release>:/O2 /GL>)
    target_link_options(verifySN PRIVATE $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>)
else()
    target_compile_options(verifySN PRIVATE -Wall -Wextra $<$<CONFIG:Release>:-O2 -ffunction-sections -fdata-sections>)
    target_link_options(verifySN PRIVATE $<$<CONFIG:Release>:-Wl,--gc-sections -s>)
endif()