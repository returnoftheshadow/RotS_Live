# Standalone native C++17 build for rotstool on POSIX hosts (64-bit macOS, Linux) without -m32,
# libcrypt, or the legacy game server targets.
cmake_minimum_required(VERSION 3.18...3.28)

project(rotstool
    DESCRIPTION "Return of the Shadow offline data tool"
    LANGUAGES CXX
)

include(CTest)

get_property(ROTS_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT ROTS_IS_MULTI_CONFIG)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
    endif()
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(ROTS_SRC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
get_filename_component(ROTS_REPO_ROOT "${ROTS_SRC_ROOT}/.." ABSOLUTE)

# Keep standalone binaries separate from the server's bin/ directory unless overridden.
set(ROTS_BIN_DIR "${CMAKE_CURRENT_BINARY_DIR}/bin" CACHE PATH "Output directory for rotstool binaries")

include("${ROTS_SRC_ROOT}/cmake/RotsLeaf.cmake")
include("${ROTS_SRC_ROOT}/cmake/RotsGuards.cmake")

# Load the offline component closure natively (RotsLeaf auto-loads transitive dependencies).
set(ROTSTOOL_LEAF_LIST
    account_domain
    catalog_exporters
    character_creation
    class_catalog
    clocks
    diagnostic_log
    dice
    domain_ids
    equipment_ratings
    json
    legacy_archive
    legacy_player_codec
    outcome
    persistence_codec
    persistence_dto
    staff_codecs
    storage_fs
    storage_keys
    storage_ports
    text_formatting
    world_catalog
    world_codecs
)
foreach(component IN LISTS ROTSTOOL_LEAF_LIST)
    if(NOT TARGET RotS::${component})
        add_subdirectory("${ROTS_SRC_ROOT}/${component}" "${CMAKE_CURRENT_BINARY_DIR}/${component}")
    endif()
endforeach()

include("${ROTS_SRC_ROOT}/cmake/RotstoolTargets.cmake")

if(BUILD_TESTING)
    include("${ROTS_SRC_ROOT}/cmake/RotsGoogleTest.cmake")
    include(GoogleTest)

    add_executable(rotstool_tests
        ${ROTSTOOL_COMMAND_SOURCES}
        "${ROTS_SRC_ROOT}/tests/rotstool_command_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_catalog_objects_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_legacy_commands_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_operational_import_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_operational_publish_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_operational_roundtrip_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_path_boundary_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_players_import_tests.cpp"
        "${ROTS_SRC_ROOT}/tests/rotstool_player_names_tests.cpp"
    )
    target_include_directories(rotstool_tests PRIVATE
        "${ROTS_SRC_ROOT}/tools/rotstool"
        "${ROTS_SRC_ROOT}/tests"
    )
    target_link_libraries(rotstool_tests PRIVATE
        ${ROTSTOOL_LIBRARIES}
        GTest::gtest
        GTest::gtest_main
    )
    rots_strict(rotstool_tests)
    set_target_properties(rotstool_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
    )

    gtest_discover_tests(rotstool_tests
        DISCOVERY_MODE PRE_TEST
        WORKING_DIRECTORY "${ROTS_REPO_ROOT}"
    )

    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    include("${ROTS_SRC_ROOT}/cmake/RotstoolTests.cmake")
endif()

rots_verify_rotstool_guards("${ROTS_SRC_ROOT}")
