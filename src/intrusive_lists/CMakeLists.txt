cmake_minimum_required(VERSION 3.18...3.28)
project(rots_intrusive_lists LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(intrusive_lists
    LAYER 0
    TESTS tests/intrusive_lists_tests.cpp
)
