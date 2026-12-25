cmake_minimum_required(VERSION 3.18...3.28)
project(rots_old_enchantments LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(old_enchantments
    LAYER 1
    PUBLIC_DEPENDS bit_flags persistence_dto
    SOURCES
        old_enchantments.cpp
    TESTS
        tests/old_enchantments_tests.cpp
)
