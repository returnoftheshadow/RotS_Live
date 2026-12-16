cmake_minimum_required(VERSION 3.18...3.28)
project(rots_color_palette LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(color_palette
    LAYER 0
    PRIVATE_DEPENDS text_formatting
    SOURCES color_palette.cpp
    TESTS tests/color_palette_tests.cpp
)
