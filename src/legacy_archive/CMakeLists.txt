cmake_minimum_required(VERSION 3.18...3.28)
project(rots_legacy_archive LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(legacy_archive
    LAYER 2
    PUBLIC_DEPENDS outcome
    PRIVATE_DEPENDS storage_keys text_formatting
    SOURCES legacy_character_archive.cpp
    TESTS tests/legacy_character_archive_tests.cpp
)
