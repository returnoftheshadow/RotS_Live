cmake_minimum_required(VERSION 3.18...3.28)
project(rots_roster_order LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(roster_order
    LAYER 2
    PRIVATE_DEPENDS class_catalog text_formatting
    SOURCES roster_order.cpp
    TESTS tests/roster_order_tests.cpp
)
