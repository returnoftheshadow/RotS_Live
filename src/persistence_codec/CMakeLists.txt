cmake_minimum_required(VERSION 3.18...3.28)
project(rots_persistence_codec LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(persistence_codec
    LAYER 1
    PUBLIC_DEPENDS persistence_dto outcome bit_flags
    PRIVATE_DEPENDS json color_palette
    SOURCES
        account.cpp
        character.cpp
        document.cpp
        identity.cpp
        legacy_binary.cpp
        legacy_player.cpp
        objects.cpp
        old_enchantments.cpp
        player_codec.cpp
    TESTS
        tests/old_enchantments_tests.cpp
        tests/player_codec_tests.cpp
)
