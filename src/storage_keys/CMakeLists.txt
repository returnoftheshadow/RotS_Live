cmake_minimum_required(VERSION 3.18...3.28)
project(rots_storage_keys LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(storage_keys
    LAYER 1
    PRIVATE_DEPENDS text_formatting
    SOURCES
        game_player_paths.cpp
        identity.cpp
        player_file_name.cpp
        player_paths.cpp
        portable_name.cpp
    TESTS
        tests/game_player_paths_tests.cpp
        tests/identity_tests.cpp
        tests/player_file_name_tests.cpp
        tests/player_paths_tests.cpp
        tests/portable_name_tests.cpp
)
