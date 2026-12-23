cmake_minimum_required(VERSION 3.18...3.28)
project(rots_character_creation LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(character_creation
    LAYER 2
    PUBLIC_DEPENDS class_catalog persistence_dto dice outcome domain_ids
    PRIVATE_DEPENDS text_formatting
    SOURCES
        ability_rolls.cpp
        character_initializer.cpp
        character_progression.cpp
        experience.cpp
        maximum_pools.cpp
        practice_sessions.cpp
        skill_knowledge.cpp
        stat_rise.cpp
    TESTS
        tests/ability_rolls_tests.cpp
        tests/character_initializer_tests.cpp
        tests/character_progression_tests.cpp
        tests/experience_tests.cpp
        tests/maximum_pools_tests.cpp
        tests/practice_sessions_tests.cpp
        tests/skill_knowledge_tests.cpp
        tests/stat_rise_tests.cpp
)
