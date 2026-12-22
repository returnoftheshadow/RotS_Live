cmake_minimum_required(VERSION 3.18...3.28)
project(rots_typed_commands LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(typed_commands
    LAYER 0
    PRIVATE_DEPENDS text_formatting
    SOURCES input_command_parser.cpp
    TESTS tests/input_command_parser_tests.cpp
)
