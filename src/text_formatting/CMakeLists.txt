cmake_minimum_required(VERSION 3.18...3.28)
project(rots_text_formatting LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(text_formatting
    LAYER 0
    SOURCES number_text.cpp argument_split.cpp time_report.cpp
    TESTS
        tests/ascii_tests.cpp
        tests/number_text_tests.cpp
        tests/argument_split_tests.cpp
        tests/time_report_tests.cpp
)
