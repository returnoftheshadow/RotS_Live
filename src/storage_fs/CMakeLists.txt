cmake_minimum_required(VERSION 3.18...3.28)
project(rots_storage_fs LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)
endif()
include(../cmake/RotsLeaf.cmake)
rots_leaf(storage_fs
    LAYER 2
    PUBLIC_DEPENDS storage_ports diagnostic_log legacy_player_codec outcome
    PRIVATE_DEPENDS persistence_codec staff_codecs world_codecs storage_keys text_formatting
    SOURCES
        world_files.cpp
        player_files.cpp
        player_id_counter.cpp
        game_player_paths.cpp
        player_import_plan.cpp
        player_roster.cpp
        player_scan.cpp
        player_migration.cpp
        atomic_file_store.cpp
        ban_files.cpp
        board_files.cpp
        mail_files.cpp
        pkill_files.cpp
        storage_paths.cpp
        used_player_ids.cpp
    TESTS
        tests/ban_files_tests.cpp
        tests/board_files_tests.cpp
        tests/mail_files_tests.cpp
        tests/pkill_files_tests.cpp
        tests/world_files_tests.cpp
        tests/storage_fs_tests.cpp
        tests/player_files_tests.cpp
        tests/player_id_counter_tests.cpp
        tests/player_import_plan_tests.cpp
        tests/player_roster_tests.cpp
        tests/player_scan_tests.cpp
        tests/used_player_ids_tests.cpp
)

if(TARGET rots_storage_fs_test_objects)
    target_link_libraries(rots_storage_fs_test_objects PRIVATE RotS::persistence_codec)
endif()
