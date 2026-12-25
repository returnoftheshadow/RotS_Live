cmake_minimum_required(VERSION 3.18...3.28)
project(rots_world_codecs LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(world_codecs
    LAYER 1
    PUBLIC_DEPENDS persistence_dto outcome
    PRIVATE_DEPENDS text_formatting
    SOURCES world_codec.cpp
    TESTS tests/world_codecs_tests.cpp
)
