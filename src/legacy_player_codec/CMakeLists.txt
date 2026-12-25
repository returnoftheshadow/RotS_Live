cmake_minimum_required(VERSION 3.18...3.28)
project(rots_legacy_player_codec LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(legacy_player_codec
    LAYER 1
    PUBLIC_DEPENDS persistence_dto
    PRIVATE_DEPENDS color_palette persistence_codec text_formatting
    SOURCES
        legacy_binary.cpp
        legacy_password.cpp
        legacy_player.cpp
        legacy_player_id.cpp
    TESTS
        tests/legacy_migration_adapter_tests.cpp
        tests/legacy_password_tests.cpp
        tests/legacy_player_id_tests.cpp
        tests/rescued_inventory_tests.cpp
)
