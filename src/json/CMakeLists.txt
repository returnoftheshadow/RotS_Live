cmake_minimum_required(VERSION 3.18...3.28)
project(rots_json LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(json
    LAYER 0
    SOURCES json_utils.cpp
    PUBLIC_DEPENDS outcome
    TESTS tests/json_utils_tests.cpp
)
