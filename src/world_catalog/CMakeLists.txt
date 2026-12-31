cmake_minimum_required(VERSION 3.18...3.28)
project(rots_world_catalog LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(world_catalog
    LAYER 2
    PUBLIC_DEPENDS storage_ports persistence_dto domain_ids diagnostic_log
    SOURCES world_catalog.cpp world_compiler.cpp validation.cpp mudlle.cpp
    TESTS tests/world_catalog_tests.cpp
)
