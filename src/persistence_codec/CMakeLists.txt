cmake_minimum_required(VERSION 3.18...3.28)
project(rots_persistence_codec LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(persistence_codec
    LAYER 1
    PUBLIC_DEPENDS persistence_dto
    PRIVATE_DEPENDS json color_palette storage_keys bit_flags
    SOURCES
        account.cpp
        canonical_int_diff.cpp
        character.cpp
        character_schema_rules.cpp
        claim.cpp
        document.cpp
        object_schema_rules.cpp
        objects.cpp
        player_codec.cpp
        saved_names.cpp
    TESTS
        tests/document_tests.cpp
        tests/player_codec_tests.cpp
        tests/claim_codec_tests.cpp
        tests/saved_names_tests.cpp
)

if(TARGET rots_persistence_codec_test_objects)
    target_link_libraries(rots_persistence_codec_test_objects PRIVATE RotS::json)
endif()
