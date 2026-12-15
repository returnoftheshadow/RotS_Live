cmake_minimum_required(VERSION 3.18...3.28)
project(rots_boot_options LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(boot_options
    LAYER 0
    SOURCES boot_options.cpp
    PRIVATE_DEPENDS json
    TESTS tests/boot_options_tests.cpp
)
