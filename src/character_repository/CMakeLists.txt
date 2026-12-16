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
        character_creation
        diagnostic_log
        domain_ids
        bit_flags
    PRIVATE_DEPENDS class_catalog persistence_codec text_formatting
    SOURCES
        character_repository.cpp
        old_enchantments.cpp
        player_directory.cpp
        roster_order.cpp
    TESTS
        tests/character_repository_tests.cpp
        tests/old_enchantments_tests.cpp
        tests/player_directory_tests.cpp
        tests/roster_order_tests.cpp
)
