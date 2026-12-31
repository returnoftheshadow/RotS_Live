cmake_minimum_required(VERSION 3.18...3.28)
project(rots_storage_ports LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(storage_ports
    LAYER 1
    PUBLIC_DEPENDS persistence_dto outcome domain_ids
    TESTS tests/storage_ports_tests.cpp
)
