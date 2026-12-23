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
    PRIVATE_DEPENDS json color_palette storage_keys text_formatting
    SOURCES
        account.cpp
        ban_codec.cpp
        board_codec.cpp
        mail_codec.cpp
        kill_codec.cpp
        operational_json.cpp
        canonical_int_diff.cpp
        character.cpp
        character_direct.cpp
        character_schema_rules.cpp
        claim.cpp
        document.cpp
        inventory_direct.cpp
        legacy_binary.cpp
        legacy_password.cpp
        legacy_player.cpp
        legacy_player_id.cpp
        object_schema_rules.cpp
        objects.cpp
        old_enchantments.cpp
        player_codec.cpp
    TESTS
        tests/old_enchantments_tests.cpp
        tests/operational_contract_tests.cpp
        tests/board_codec_tests.cpp
        tests/mail_codec_tests.cpp
        tests/ban_codec_tests.cpp
        tests/kill_codec_tests.cpp
        tests/operational_json_tests.cpp
        tests/player_codec_tests.cpp
        tests/claim_codec_tests.cpp
        tests/legacy_password_tests.cpp
        tests/legacy_player_id_tests.cpp
        tests/rescued_inventory_tests.cpp
)

if(TARGET rots_persistence_codec_test_objects)
    target_link_libraries(rots_persistence_codec_test_objects PRIVATE RotS::json)
endif()
