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

option(ROTS_SUPPRESS_TEST_WARNINGS "Suppress compiler warnings when building the test target" ON)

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

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/RotsGuards.cmake)
add_library(rots_legacy_options INTERFACE)
target_link_libraries(rots_legacy_options INTERFACE rots_codegen)
if(ROTS_SUPPRESS_TEST_WARNINGS)
    target_compile_options(rots_legacy_options INTERFACE -g -w)
else()
    target_compile_options(rots_legacy_options INTERFACE -g -Wall -Wextra -Werror=unused-result)
endif()

include(cmake/RotsComponent.cmake)
# Use the same dependency-first inventory as the native CI builds.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS components/standalone.txt)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/components/standalone.txt" standalone)
if(BUILD_TESTING)
    add_custom_target(check_components)
endif()
foreach(component IN LISTS standalone)
    if(NOT component MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR "Invalid component name: ${component}")
    endif()
    add_subdirectory("${component}")
    rots_register_leaf("${component}")
endforeach()
include(components/legacy_entities_and_world.cmake)
include(components/legacy_gameplay_combat_magic.cmake)
include(components/legacy_gameplay_world_actors.cmake)
include(components/legacy_olc_authoring.cmake)
include(components/legacy_session_and_transport.cmake)

get_property(ROTS_SERVER_SOURCES GLOBAL PROPERTY ROTS_ALL_LEGACY_SOURCES)
get_property(ROTS_TEST_SOURCES GLOBAL PROPERTY ROTS_ALL_TEST_SOURCES)
get_property(ROTS_SERVER_LIBRARIES GLOBAL PROPERTY ROTS_PROD_OBJECT_TARGETS)
get_property(ROTS_TEST_LIBRARIES GLOBAL PROPERTY ROTS_TEST_OBJECT_TARGETS)
get_property(ROTS_COMPONENT_LIBRARIES GLOBAL PROPERTY ROTS_LEAF_TARGETS)
list(REMOVE_ITEM ROTS_COMPONENT_LIBRARIES rots_net)
list(APPEND ROTS_SERVER_LIBRARIES RotS::net ${ROTS_COMPONENT_LIBRARIES})
list(APPEND ROTS_TEST_LIBRARIES RotS::net ${ROTS_COMPONENT_LIBRARIES})
get_property(declarations GLOBAL PROPERTY ROTS_COMPONENT_DECLARATIONS)
string(REPLACE ";" "\n" declarations "${declarations}")
file(WRITE "${PROJECT_BINARY_DIR}/components.txt" "${declarations}\n")

add_executable(ageland main.cpp)
target_compile_options(ageland PRIVATE
    -w
    -g
)
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
target_link_options(ageland PRIVATE -g -rdynamic)
# A bare "crypt" lets the linker find the libcrypt that matches -m32; a find_library() path
# can resolve to the 64-bit library on a multilib host.
target_link_libraries(ageland PRIVATE ${ROTS_SERVER_LIBRARIES} rots_codegen crypt)
set_target_properties(ageland PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
)

# rotstool's commands; also built into the unit tests.
set(ROTSTOOL_COMMAND_SOURCES
    tools/rotstool/rotstool_command.cpp
    tools/rotstool/catalog_objects_command.cpp
    tools/rotstool/operational_import_command.cpp
    tools/rotstool/operational_import_report.cpp
    tools/rotstool/operational_preflight.cpp
    tools/rotstool/operational_publish.cpp
    tools/rotstool/fixture_spec_parser.cpp
    tools/rotstool/fixture_character_maker.cpp
    tools/rotstool/fixture_lib_writer.cpp
    tools/rotstool/fixtures_write_command.cpp
    tools/rotstool/private_publication.cpp
)

# Explicit offline target closure for rotstool (no legacy server, net, editor, wizard, or harness).
set(ROTSTOOL_LIBRARIES
    RotS::account_domain
    RotS::catalog_exporters
    RotS::character_creation
    RotS::class_catalog
    RotS::clocks
    RotS::diagnostic_log
    RotS::dice
    RotS::domain_ids
    RotS::json
    RotS::outcome
    RotS::persistence_codec
    RotS::persistence_dto
    RotS::storage_fs
    RotS::storage_ports
    RotS::text_formatting
    RotS::world_catalog
    RotS::world_codecs
)
# Canonical target names allowed anywhere in rotstool's transitive link graph (even if unused).
set(ROTSTOOL_ALLOWED_TARGETS
    rots_account_domain
    rots_bit_flags
    rots_catalog_exporters
    rots_character_creation
    rots_class_catalog
    rots_clocks
    rots_codegen
    rots_color_palette
    rots_diagnostic_log
    rots_dice
    rots_domain_ids
    rots_json
    rots_outcome
    rots_persistence_codec
    rots_persistence_dto
    rots_storage_fs
    rots_storage_ports
    rots_text_formatting
    rots_world_catalog
    rots_world_codecs
)

# Standalone offline CLI tool; intentionally excludes src/ from its include paths.
add_executable(rotstool tools/rotstool/main.cpp ${ROTSTOOL_COMMAND_SOURCES})
target_include_directories(rotstool PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/rotstool"
)
target_compile_options(rotstool PRIVATE
    -w
    -g
)
# crypt is required by CryptPasswordHasher in tools/rotstool/fixture_lib_writer.cpp.
target_link_libraries(rotstool PRIVATE ${ROTSTOOL_LIBRARIES} rots_codegen crypt)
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
target_compile_options(ageland_harness PRIVATE
    -w
    -g
)
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
target_link_options(ageland_harness PRIVATE -g -rdynamic)
target_link_libraries(ageland_harness PRIVATE
    ${ROTS_SERVER_LIBRARIES}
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

    get_property(component_tests GLOBAL PROPERTY ROTS_COMPONENT_TEST_OBJECTS)
    add_executable(ageland_tests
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
    if(ROTS_SUPPRESS_TEST_WARNINGS)
        target_compile_options(ageland_tests PRIVATE -w)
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
        ${ROTS_TEST_LIBRARIES}
        ${component_tests}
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
        -Wl,--wrap=listen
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

    # The root test target only requests ageland and ageland_tests.
    get_property(header_targets GLOBAL PROPERTY ROTS_HEADER_TARGETS)
    add_dependencies(ageland_tests ageland_harness rotstool ${header_targets})
    rots_check_symbols(ageland "run_the_game(" "harness::,rotstool::")
    rots_check_symbols(ageland_harness "run_the_game(,harness::" "rotstool::")
    rots_check_symbols(rotstool "rotstool::run_rotstool(" "run_the_game(,init_socket(,rots_net::,shape_center(,harness::")
endif()

rots_guard_binary(ageland "harness|tools/rotstool")
rots_guard_binary(ageland_harness "tools/rotstool")
rots_guard_binary(rotstool "harness|net|character_repository")
rots_guard_allowlist(rotstool "${ROTSTOOL_ALLOWED_TARGETS}" "crypt")
rots_make_manifest()

add_executable(persistence_perf_benchmark EXCLUDE_FROM_ALL tests/persistence_perf_benchmark.cpp)
target_link_libraries(persistence_perf_benchmark PRIVATE
    rots_codegen
    RotS::character_repository
    RotS::storage_fs
    RotS::persistence_codec
)
target_compile_options(persistence_perf_benchmark PRIVATE -g)
rots_strict(persistence_perf_benchmark)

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
    file(GLOB ROTS_FORMAT_FILES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/*/include/rots/*/*.h"
    )
    add_custom_target(format
        COMMAND "${CLANG_FORMAT_EXECUTABLE}" -i -style=WebKit ${ROTS_FORMAT_FILES}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Formatting source files with clang-format"
        VERBATIM
    )
endif()

if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    include(cmake/RotstoolTests.cmake)
else()
    find_package(Python3 COMPONENTS Interpreter)
endif()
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
