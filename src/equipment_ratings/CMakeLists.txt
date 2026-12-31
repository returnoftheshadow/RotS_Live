cmake_minimum_required(VERSION 3.18...3.28)
project(rots_equipment_ratings LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(equipment_ratings
    LAYER 2
    PRIVATE_DEPENDS class_catalog
    SOURCES
        armor_absorb.cpp
        swing_speed.cpp
        weapon_damage.cpp
        weapon_hit_type.cpp
    TESTS
        tests/armor_absorb_tests.cpp
        tests/swing_speed_tests.cpp
        tests/weapon_damage_tests.cpp
        tests/weapon_hit_type_tests.cpp
)
