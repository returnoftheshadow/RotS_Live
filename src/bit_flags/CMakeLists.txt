cmake_minimum_required(VERSION 3.18...3.28)
project(rots_bit_flags LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(bit_flags
    LAYER 0
    SOURCES bit_flags.cpp
    TESTS tests/base_utils_tests.cpp tests/bit_flags_tests.cpp
)
