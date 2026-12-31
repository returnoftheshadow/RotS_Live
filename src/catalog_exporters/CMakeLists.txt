cmake_minimum_required(VERSION 3.18...3.28)
project(rots_catalog_exporters LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(catalog_exporters
    LAYER 2
    PUBLIC_DEPENDS outcome domain_ids persistence_dto
    PRIVATE_DEPENDS equipment_ratings text_formatting
    SOURCES object_catalog.cpp
    TESTS tests/object_catalog_tests.cpp
)
