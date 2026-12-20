# Use the real CLI sources. Only the probe's copy of the writer compiles the legacy
# ROTS_READBACK_PROBE hook and links the server libraries for tests/rotstool_readback_failure.cpp.
get_target_property(probe_sources rotstool SOURCES)
set(fixture_writer tools/rotstool/fixture_lib_writer.cpp)
list(REMOVE_ITEM probe_sources "${fixture_writer}")
add_library(rotstool_readback_writer OBJECT "${fixture_writer}")
target_compile_definitions(rotstool_readback_writer PRIVATE
    ROTS_READBACK_PROBE
    read_account_object_file=read_fixture_objects
)
add_executable(rotstool_readback_probe
    ${probe_sources}
    $<TARGET_OBJECTS:rotstool_readback_writer>
    "${ROTS_REPO_ROOT}/tests/rotstool_readback_failure.cpp"
)
foreach(target IN ITEMS rotstool_readback_writer rotstool_readback_probe)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "$<TARGET_PROPERTY:rotstool,INCLUDE_DIRECTORIES>"
    )
    target_compile_options(${target} PRIVATE "$<TARGET_PROPERTY:rotstool,COMPILE_OPTIONS>")
    target_link_libraries(${target} PRIVATE ${ROTS_SERVER_LIBRARIES} rots_codegen crypt)
endforeach()
# Keep the fault-injecting executable in the build tree, outside the runtime bin directory.
set_target_properties(rotstool_readback_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-tools"
)
add_dependencies(ageland_tests rotstool_readback_probe)

add_test(NAME rotstool_dependency_baseline
    COMMAND "${Python3_EXECUTABLE}" "${ROTS_REPO_ROOT}/tests/rotstool_isolation.py"
        "$<TARGET_FILE:rotstool>"
)
add_test(NAME rotstool_dependency_negative
    COMMAND "${Python3_EXECUTABLE}" "${ROTS_REPO_ROOT}/tests/rotstool_dependency_negative.py"
)
# The exact seeded rolls depend on the C library linked into the 32-bit tool.
include(CheckCXXSymbolExists)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_FLAGS -m32)
check_cxx_symbol_exists(__GLIBC__ "cstdlib" ROTS_USES_GLIBC)
cmake_pop_check_state()
set(fixture_options "")
if(NOT ROTS_USES_GLIBC)
    list(APPEND fixture_options --portable-random)
endif()
add_test(NAME rotstool_fixture_smoke
    COMMAND "${Python3_EXECUTABLE}" "${ROTS_REPO_ROOT}/tests/rotstool_fixture_smoke.py"
        "$<TARGET_FILE:rotstool>" --readback-tool "$<TARGET_FILE:rotstool_readback_probe>"
        ${fixture_options}
)
add_test(NAME rotstool_operational_import
    COMMAND "${Python3_EXECUTABLE}" "${ROTS_REPO_ROOT}/tests/operational_import_smoke.py"
        "$<TARGET_FILE:rotstool>" --large
)
set_tests_properties(
    rotstool_dependency_baseline
    rotstool_dependency_negative
    rotstool_fixture_smoke
    rotstool_operational_import
    PROPERTIES LABELS rotstool TIMEOUT 300
)
