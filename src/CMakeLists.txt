# 3.18 is the oldest CMake supported (README) and 3.28 the newest CI exercises; newer CMake
# applies policies only up to 3.28.
cmake_minimum_required(VERSION 3.18...3.28)

# The compiler is chosen by the caller (-DCMAKE_CXX_COMPILER=g++ in the root Makefile and
# README), never forced here, so a CXX or toolchain choice is not silently overridden.
project(RotS
    DESCRIPTION "Return of the Shadow MUD server"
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

# One project-wide standard rather than per-target compile features: this is an application
# with no downstream consumers, and it pins exactly -std=c++17 whatever the compiler's default.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# compile_commands.json in the build tree lets clang-tidy and editors see each file's flags.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ROTS_SUPPRESS_TEST_WARNINGS
    "Build sources not in ROTS_WARNING_CLEAN_SOURCES with -w; OFF builds everything in the test target with -Wall -Wextra and makes a discarded [[nodiscard]] result an error"
    ON
)

include(CheckCXXSourceCompiles)
# A 64-bit host needs its 32-bit C++ toolchain and 32-bit libcrypt (g++-multilib and
# libcrypt-dev:i386, or the distribution's equivalents); without them the build would fail at
# the first compile or link with a less clear error.
set(CMAKE_REQUIRED_FLAGS -m32)
set(CMAKE_REQUIRED_LINK_OPTIONS -m32)
set(CMAKE_REQUIRED_LIBRARIES crypt)
check_cxx_source_compiles(
    "int main() { static_assert(sizeof(void*) == 4, \"32-bit\"); return 0; }"
    ROTS_HAS_32BIT_TOOLCHAIN
)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
unset(CMAKE_REQUIRED_LIBRARIES)
if(NOT ROTS_HAS_32BIT_TOOLCHAIN)
    # Forget the failed result so the next configure checks again.
    unset(ROTS_HAS_32BIT_TOOLCHAIN CACHE)
    message(FATAL_ERROR
        "RotS builds 32-bit (-m32), and this host cannot compile and link a 32-bit program "
        "against libcrypt. Install the 32-bit C++ toolchain and libcrypt, for example "
        "g++-multilib, libc6-dev-i386 and libcrypt-dev:i386, then configure a fresh build "
        "directory.")
endif()

# Settings that change what the compiled code does, not only how it is built. The live server
# is 32-bit with unsigned char, and its binary player and object files depend on that layout.
# Everything compiled from the server's sources links this target, so the tests exercise the
# code that ships. src/Makefile's ROTS_CXXFLAGS repeats these flags for the Makefile build;
# change both together.
add_library(rots_codegen INTERFACE)
target_compile_options(rots_codegen INTERFACE
    -m32
    -funsigned-char
    -fstrict-aliasing
)
target_link_options(rots_codegen INTERFACE -m32)

get_filename_component(ROTS_REPO_ROOT "${PROJECT_SOURCE_DIR}/.." ABSOLUTE)
# A second build tree (an ASan or scratch build) can point this elsewhere so it does not
# overwrite the primary tree's bin/ageland.
set(ROTS_BIN_DIR "${ROTS_REPO_ROOT}/bin" CACHE PATH "Output directory for the ageland and tests binaries")
set(ROTS_LOG_DIR "${ROTS_REPO_ROOT}/log")
set(ROTS_LIB_DIR "${ROTS_REPO_ROOT}/lib")

set(ROTS_SERVER_SOURCES
    act_comm.cpp
    act_info.cpp
    act_move.cpp
    act_obj1.cpp
    act_obj2.cpp
    act_offe.cpp
    act_othe.cpp
    act_soci.cpp
    act_wiz.cpp
    account_management.cpp
    account_cache.cpp
    account_ppc.cpp
    account_index.cpp
    account_errors.cpp
    roster_cache.cpp
    character_json.cpp
    exploits_json.cpp
    json_utils.cpp
    objects_json.cpp
    ban.cpp
    battle_mage_handler.cpp
    big_brother.cpp
    boards.cpp
    char_utils.cpp
    char_utils_combat.cpp
    class_menu.cpp
    clerics.cpp
    color.cpp
    comm.cpp
    config.cpp
    consts.cpp
    crashsave_schedule.cpp
    damage_meters.cpp
    db.cpp
    fight.cpp
    freed_watch.cpp
    game_heartbeat.cpp
    game_time_text.cpp
    graph.cpp
    handler.cpp
    input_command_parser.cpp
    interpre.cpp
    lap_timer.cpp
    legacy_character_archive.cpp
    limits.cpp
    log_once.cpp
    mage.cpp
    mail.cpp
    mob_csv_extract.cpp
    mob_options.cpp
    mob_walker.cpp
    mob_progs/shopkeeper.cpp
    mob_progs/banker.cpp
    mob_progs/ranger_prog.cpp
    mob_progs/mage_prog.cpp
    game_boot_options.cpp
    mobact.cpp
    modify.cpp
    msdp_autoexits_bit.cpp
    msdp_mode.cpp
    mudlle.cpp
    mudlle2.cpp
    mystic.cpp
    note_writing.cpp
    number_text.cpp
    obj2html.cpp
    object_skins.cpp
    object_text.cpp
    object_utils.cpp
    objsave.cpp
    olog_hai.cpp
    owned_character.cpp
    perf_monitor.cpp
    perf_stats.cpp
    perf_text.cpp
    pkill.cpp
    player_file_finalize.cpp
    player_id_record.cpp
    profession_points.cpp
    profs.cpp
    prompt_marker.cpp
    protocol.cpp
    ranger.cpp
    real_time_tick_schedule.cpp
    room_exits.cpp
    save_benchmark.cpp
    savebench.cpp
    script.cpp
    server_startup.cpp
    shapemdl.cpp
    shapemob.cpp
    shapeobj.cpp
    shaperom.cpp
    shapescript.cpp
    shape_copy.cpp
    shapezon.cpp
    shop.cpp
    signal_requests.cpp
    signals.cpp
    skill_timer.cpp
    spec_ass.cpp
    spec_pro.cpp
    spell_pa.cpp
    standard_classes.cpp
    utility.cpp
    weapon_master_handler.cpp
    weather.cpp
    wild_fighting_handler.cpp
    world_clock.cpp
    zone.cpp
)

# Sources, relative to src/, that compile with -Wall -Wextra; every other source compiles with
# -w. Add a new source file here when it is added to the build.
set(ROTS_WARNING_CLEAN_SOURCES)

# GCC's -w overrides -Wall wherever both appear, so warnings are chosen per source file
# rather than per target. With ROTS_SUPPRESS_TEST_WARNINGS off, the test target compiles the
# same files with warnings, so -w goes on the other targets instead (rots_quiet_target).
function(rots_set_source_warnings)
    if(NOT ROTS_SUPPRESS_TEST_WARNINGS)
        return()
    endif()
    foreach(ROTS_SOURCE IN LISTS ARGN)
        if(ROTS_SOURCE IN_LIST ROTS_WARNING_CLEAN_SOURCES)
            set_source_files_properties(${ROTS_SOURCE} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
        else()
            set_source_files_properties(${ROTS_SOURCE} PROPERTIES COMPILE_OPTIONS -w)
        endif()
    endforeach()
endfunction()

# Compile a program's own copy of the sources quietly while the test target reports on them.
function(rots_quiet_target target)
    if(NOT ROTS_SUPPRESS_TEST_WARNINGS)
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

set(ROTS_TEST_SOURCES
    tests/barter_vendor_tests.cpp
    tests/banker_tests.cpp
    tests/keyring_tests.cpp
    tests/ranger_prog_tests.cpp
    tests/mage_prog_tests.cpp
    tests/guild_practice_tests.cpp
    tests/game_boot_options_tests.cpp
    tests/resistance_tests.cpp
    tests/resist_item_slot_tests.cpp
    tests/battle_mage_handler_tests.cpp
    tests/big_brother_tests.cpp
    tests/account_management_tests.cpp
    tests/account_cache_tests.cpp
    tests/account_index_tests.cpp
    tests/account_errors_tests.cpp
    tests/roster_cache_tests.cpp
    tests/account_ppc_tests.cpp
    tests/account_management_assets_header_compile.cpp
    tests/account_management_identity_header_compile.cpp
    tests/account_management_migration_header_compile.cpp
    tests/account_management_presentation_header_compile.cpp
    tests/account_management_storage_header_compile.cpp
    tests/account_management_types_header_compile.cpp
    tests/act_comm_tests.cpp
    tests/act_wiz_tests.cpp
    tests/CharPlayerDataBuilder.cpp
    tests/char_utils_tests.cpp
    tests/character_json_tests.cpp
    tests/color_tests.cpp
    tests/crashsave_schedule_tests.cpp
    tests/current_time_phase_tests.cpp
    tests/damage_meters_tests.cpp
    tests/damage_tests.cpp
    tests/db_loader_tests.cpp
    tests/delayed_command_target_check_tests.cpp
    tests/exploit_record_tests.cpp
    tests/exploits_json_tests.cpp
    tests/input_command_parser_tests.cpp
    tests/interpre_account_menu_tests.cpp
    tests/login_entry_tests.cpp
    tests/player_id_record_tests.cpp
    tests/msdp_autoexits_bit_tests.cpp
    tests/intrusive_list_tests.cpp
    tests/room_lists_tests.cpp
    tests/fight_proc_tests.cpp
    tests/game_heartbeat_tests.cpp
    tests/game_time_text_tests.cpp
    tests/mage_tests.cpp
    tests/mystic_tests.cpp
    tests/ranger_tests.cpp
    tests/ranger_shoot_tests.cpp
    tests/expose_elements_tests.cpp
    tests/ObjFlagDataBuilder.cpp
    tests/json_utils_tests.cpp
    tests/kill_experience_tests.cpp
    tests/lap_timer_tests.cpp
    tests/perf_monitor_tests.cpp
    tests/perf_stats_tests.cpp
    tests/perf_text_tests.cpp
    tests/limits_tests.cpp
    tests/log_once_tests.cpp
    tests/affect_join_tests.cpp
    tests/affect_tick_tests.cpp
    tests/raw_kill_kit_flag_tests.cpp
    tests/quiet_gear_change_tests.cpp
    tests/room_light_tests.cpp
    tests/weather_tests.cpp
    tests/mob_options_tests.cpp
    tests/mob_walker_tests.cpp
    tests/sprintbit_tests.cpp
    tests/script_flow_tests.cpp
    tests/script_command_tests.cpp
    tests/object_trigger_extract_tests.cpp
    tests/character_trigger_extract_tests.cpp
    tests/freed_watch_tests.cpp
    tests/memory_release_tests.cpp
    tests/combat_movement_extract_tests.cpp
    tests/death_and_damage_paths_tests.cpp
    tests/spec_pro_tests.cpp
    tests/read_mobile_bounds_tests.cpp
    tests/stay_zone_death_tests.cpp
    tests/loader_editor_bounds_tests.cpp
    tests/spell_affect_tests.cpp
    tests/spell_removal_tests.cpp
    tests/special_procedure_extract_tests.cpp
    tests/command_interpreter_callback_tests.cpp
    tests/command_interpreter_parsing_tests.cpp
    tests/fish_and_use_tests.cpp
    tests/mudlle_stack_tests.cpp
    tests/string_value_tests.cpp
    tests/argument_split_tests.cpp
    tests/zone_loader_tests.cpp
    tests/shape_section_tests.cpp
    tests/shop_tests.cpp
    tests/shape_copy_tests.cpp
    tests/signal_requests_tests.cpp
    tests/idle_follower_tests.cpp
    tests/room_contents_tests.cpp
    tests/room_exits_tests.cpp
    tests/negative_room_report_tests.cpp
    tests/note_writing_tests.cpp
    tests/process_output_tests.cpp
    tests/json_perf_tests.cpp
    tests/objects_json_tests.cpp
    tests/player_finalize_tests.cpp
    tests/protocol_tests.cpp
    tests/protocol_output_tests.cpp
    tests/protocol_allocation_tests.cpp
    tests/real_time_tick_schedule_tests.cpp
    net/tests/rots_net_tests.cpp
    tests/scripted_socket.cpp
    tests/comm_socket_io_tests.cpp
    tests/harness_affect_hours_schedule_tests.cpp
    tests/harness_advance_hours_request_tests.cpp
    tests/harness_request_dispatch_tests.cpp
    tests/harness_request_registry_tests.cpp
    tests/harness_schedule_registry_tests.cpp
    tests/harness_background_line_reader_tests.cpp
    tests/harness_standard_stream_channel_tests.cpp
    tests/harness_controlled_schedule_tests.cpp
    tests/harness_affect_hours_transcript_tests.cpp
    tests/harness_command_line_parser_tests.cpp
    tests/harness_options_tests.cpp
    tests/harness_run_token_tests.cpp
    tests/harness_token_entry_policy_tests.cpp
    tests/rescue_tests.cpp
    tests/save_benchmark_tests.cpp
    tests/spell_pa_tests.cpp
    tests/startup_options_tests.cpp
    tests/gtest_main.cpp
    tests/olog_hai_tests.cpp
    tests/password_login_only_tests.cpp
    tests/ascii_tests.cpp
    tests/base_utils_tests.cpp
    tests/number_text_tests.cpp
    tests/prompt_marker_tests.cpp
    tests/obj_flag_data_tests.cpp
    tests/object_skins_tests.cpp
    tests/object_text_tests.cpp
    tests/object_utils_tests.cpp
    tests/test_random_utils.cpp
    tests/test_random_utils_tests.cpp
    tests/weapon_master_handler_tests.cpp
    tests/world_clock_tests.cpp
    tests/load_scalp_tests.cpp
    tests/creation_dialogue_tests.cpp
    tests/profession_points_tests.cpp
    tests/standard_classes_tests.cpp
    tests/rotstool_command_tests.cpp
    tests/rotstool_fixture_spec_tests.cpp
    tests/rotstool_fixture_maker_tests.cpp
    tests/rotstool_fixture_lib_writer_tests.cpp
    tests/rotstool_fixtures_write_tests.cpp
    tests/legacy_migration_archive_tests.cpp
)

# The socket layer, its own project in net/ so it also builds on its own on any platform. Inside
# the server it is built with the server's 32-bit settings, like everything it links into.
add_subdirectory(net)
target_link_libraries(rots_net PUBLIC rots_codegen)

# The server's code, compiled once for every program built from it.
add_library(rots_server_objects OBJECT ${ROTS_SERVER_SOURCES})
rots_set_source_warnings(${ROTS_SERVER_SOURCES})
target_compile_options(rots_server_objects PRIVATE -g)
rots_quiet_target(rots_server_objects)
target_link_libraries(rots_server_objects PUBLIC rots_codegen RotS::net)

# The live server is built from these objects and must not contain the integration harness's
# code, which lives under harness/.
get_target_property(ROTS_SERVER_OBJECT_SOURCES rots_server_objects SOURCES)
foreach(server_source IN LISTS ROTS_SERVER_OBJECT_SOURCES)
    if(server_source MATCHES "(^|/)harness/")
        message(FATAL_ERROR "rots_server_objects compiles ${server_source}, which is the integration "
            "harness's code; harness sources belong in HARNESS_SOURCES.")
    endif()
endforeach()

add_executable(ageland main.cpp)
rots_set_source_warnings(main.cpp)
target_compile_options(ageland PRIVATE -g)
rots_quiet_target(ageland)
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
target_link_options(ageland PRIVATE -g -rdynamic)
# A bare "crypt" lets the linker find the libcrypt that matches -m32; a find_library() path
# can resolve to the 64-bit library on a multilib host.
target_link_libraries(ageland PRIVATE rots_server_objects rots_codegen crypt)
set_target_properties(ageland PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
)

# rotstool's commands; also built into the unit tests.
set(ROTSTOOL_COMMAND_SOURCES
    tools/rotstool/rotstool_command.cpp
    tools/rotstool/fixture_spec_parser.cpp
    tools/rotstool/fixture_character_maker.cpp
    tools/rotstool/fixture_lib_writer.cpp
    tools/rotstool/fixtures_write_command.cpp
    tools/rotstool/legacy_list_command.cpp
    tools/rotstool/legacy_restore_command.cpp
)

# A command-line tool for offline work on a lib, built from the server's own code.
add_executable(rotstool tools/rotstool/main.cpp ${ROTSTOOL_COMMAND_SOURCES})
target_include_directories(rotstool PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/rotstool"
)
rots_set_source_warnings(tools/rotstool/main.cpp ${ROTSTOOL_COMMAND_SOURCES})
target_compile_options(rotstool PRIVATE -g)
rots_quiet_target(rotstool)
target_link_libraries(rotstool PRIVATE rots_server_objects rots_codegen crypt)
set_target_properties(rotstool PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
)

find_package(Threads REQUIRED)

# The harness binary's own code; also built into the unit tests.
set(HARNESS_SOURCES
    harness/advance_hours_request.cpp
    harness/affect_hours_registration.cpp
    harness/affect_hours_schedule.cpp
    harness/background_line_reader.cpp
    harness/command_line_parser.cpp
    harness/harness_controlled_schedule.cpp
    harness/harness_options.cpp
    harness/harness_request_registry.cpp
    harness/real_time_registration.cpp
    harness/request_dispatch.cpp
    harness/run_token.cpp
    harness/schedule_registry.cpp
    harness/standard_stream_channel.cpp
    harness/token_entry_policy.cpp
)

# The test build of the server, whose world time advances only on the integration harness's
# requests over standard input.
add_executable(ageland_harness harness/main.cpp ${HARNESS_SOURCES})
target_include_directories(ageland_harness PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/harness"
)
rots_set_source_warnings(harness/main.cpp ${HARNESS_SOURCES})
target_compile_options(ageland_harness PRIVATE -g)
rots_quiet_target(ageland_harness)
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
target_link_options(ageland_harness PRIVATE -g -rdynamic)
target_link_libraries(ageland_harness PRIVATE
    rots_server_objects
    rots_codegen
    crypt
    Threads::Threads
)
set_target_properties(ageland_harness PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
)

if(BUILD_TESTING)
    # Built with the server's settings, so GoogleTest and the tests agree on -m32 and char
    # signedness; a system GoogleTest on a 64-bit host is 64-bit.
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/RotsGoogleTest.cmake")
    target_link_libraries(gtest PRIVATE rots_codegen)
    target_link_libraries(gtest_main PRIVATE rots_codegen)
    # GoogleTest turns on its own warnings; its sources are not ours to fix, so keep test
    # output to warnings from this project.
    target_compile_options(gtest PRIVATE -w)
    target_compile_options(gtest_main PRIVATE -w)
    include(GoogleTest)

    add_executable(ageland_tests
        ${ROTS_SERVER_SOURCES}
        ${ROTSTOOL_COMMAND_SOURCES}
        ${HARNESS_SOURCES}
        ${ROTS_TEST_SOURCES}
    )
    target_include_directories(ageland_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/rotstool"
        "${CMAKE_CURRENT_SOURCE_DIR}/harness"
    )
    target_compile_definitions(ageland_tests PRIVATE TESTING)
    # When suppressed, the server, rotstool and harness sources keep the warnings chosen above.
    if(ROTS_SUPPRESS_TEST_WARNINGS)
        rots_set_source_warnings(${ROTS_TEST_SOURCES})
    else()
        # A discarded [[nodiscard]] result, such as whether a wait freed its character, fails the
        # build. GCC's -w silences this error too, so only this configuration enforces it.
        target_compile_options(ageland_tests PRIVATE
            -Wall
            -Wextra
            -Werror=unused-result
        )
    endif()
    # rots_net has no test-only code, so the tests link the same library the server does; its
    # reads and writes still reach the scripted sockets through the --wrap options below.
    target_link_libraries(ageland_tests PRIVATE
        RotS::net
        RotS::net_test_support
        rots_codegen
        GTest::gtest
        crypt
        Threads::Threads
    )
    # Routes both number() overloads through the seeded test RNG in tests/test_random_utils.cpp,
    # and rots_net's socket reads and writes through the scripted sockets in
    # tests/scripted_socket.cpp.
    target_link_options(ageland_tests PRIVATE
        -Wl,--wrap=_Z6numberv
        -Wl,--wrap=_Z6numberii
        -Wl,--wrap=_ZN8rots_net11read_socketEiPvj
        -Wl,--wrap=_ZN8rots_net12write_socketEiPKvj
    )
    set_target_properties(ageland_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
        OUTPUT_NAME tests
    )

    gtest_discover_tests(ageland_tests
        DISCOVERY_MODE PRE_TEST
        WORKING_DIRECTORY "${ROTS_REPO_ROOT}"
    )

    # The live server must not contain the integration harness's code, so ageland's symbol table
    # may name nothing in namespace harness. Listing it needs nm, which a toolchain without
    # binutils lacks.
    if(CMAKE_NM)
        add_test(NAME ageland_has_no_harness_symbols
            COMMAND "${CMAKE_COMMAND}"
                "-DNM=${CMAKE_NM}"
                "-DBINARY=$<TARGET_FILE:ageland>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_no_harness_symbols.cmake"
        )
    else()
        message(STATUS "No nm program found: skipping the check that ageland holds no harness:: symbols.")
    endif()
endif()

set(ROTS_RUNTIME_DIRS
    "${ROTS_BIN_DIR}"
    "${ROTS_LOG_DIR}"
    "${ROTS_LIB_DIR}/misc"
    "${ROTS_REPO_ROOT}/mobs"
)
foreach(ROTS_STORE IN ITEMS players accounts account_characters plrobjs exploits)
    foreach(ROTS_BUCKET IN ITEMS A-E F-J K-O P-T U-Z ZZZ)
        list(APPEND ROTS_RUNTIME_DIRS "${ROTS_LIB_DIR}/${ROTS_STORE}/${ROTS_BUCKET}")
    endforeach()
endforeach()

add_custom_target(setup
    COMMAND "${CMAKE_COMMAND}" -E make_directory ${ROTS_RUNTIME_DIRS}
    COMMAND "${CMAKE_COMMAND}" -E touch
        "${ROTS_LOG_DIR}/lastdeath"
        "${ROTS_LIB_DIR}/last_cmds"
        "${ROTS_LIB_DIR}/misc/pklist"
    COMMENT "Creating runtime directories and placeholder files"
    VERBATIM
)

find_program(CLANG_FORMAT_EXECUTABLE clang-format)
if(CLANG_FORMAT_EXECUTABLE)
    file(GLOB_RECURSE ROTS_FORMAT_FILES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    )
    # The files are passed explicitly, so .clang-format-ignore does not apply here.
    list(FILTER ROTS_FORMAT_FILES EXCLUDE REGEX "/src/protocol\\.(cpp|h)$")
    add_custom_target(format
        COMMAND "${CLANG_FORMAT_EXECUTABLE}" -i -style=file ${ROTS_FORMAT_FILES}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Formatting source files with clang-format"
        VERBATIM
    )
endif()

find_package(Python3 COMPONENTS Interpreter)
find_program(CARGO_EXECUTABLE cargo)
if(Python3_Interpreter_FOUND AND CARGO_EXECUTABLE)
    add_custom_target(smoke_account
        COMMAND "${CARGO_EXECUTABLE}" build -p proxy
        COMMAND "${Python3_EXECUTABLE}" "${ROTS_REPO_ROOT}/tools/account_smoke.py"
        WORKING_DIRECTORY "${ROTS_REPO_ROOT}"
        COMMENT "Running the proxy-backed account smoke flow"
        VERBATIM
    )
    add_dependencies(smoke_account ageland setup)
endif()
