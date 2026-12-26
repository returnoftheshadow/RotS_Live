cmake_minimum_required(VERSION 3.18...3.28)
project(rots_persistence_dto LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(persistence_dto
    LAYER 1
    PUBLIC_DEPENDS domain_ids bit_flags outcome
    TESTS tests/persistence_dto_tests.cpp
)
