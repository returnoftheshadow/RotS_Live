cmake_minimum_required(VERSION 3.18...3.28)
project(rots_character_repository LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(character_repository
    LAYER 2
    PUBLIC_DEPENDS
        storage_ports
        persistence_dto
        world_catalog
        roster_order
        diagnostic_log
        domain_ids
    PRIVATE_DEPENDS bit_flags persistence_codec storage_keys
    SOURCES
        character_repository.cpp
        player_directory.cpp
    TESTS
        tests/character_repository_tests.cpp
        tests/player_directory_tests.cpp
)
