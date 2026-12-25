cmake_minimum_required(VERSION 3.18...3.28)
project(rots_class_catalog LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(class_catalog
    LAYER 2
    PRIVATE_DEPENDS text_formatting
    SOURCES
        playable_races.cpp
        profession_coefficient.cpp
        profession_points.cpp
        race_traits.cpp
        skill_catalog.cpp
        standard_classes.cpp
    TESTS
        tests/playable_races_tests.cpp
        tests/profession_coefficient_tests.cpp
        tests/profession_points_tests.cpp
        tests/race_traits_tests.cpp
        tests/skill_catalog_tests.cpp
        tests/standard_classes_tests.cpp
)
