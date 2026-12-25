# Shared rotstool target definitions, offline library closure, and isolation guards.
# Callers must define ROTS_SRC_ROOT (the path to src/) and include RotsGuards.cmake before
# including this module.

if(NOT DEFINED ROTS_SRC_ROOT OR ROTS_SRC_ROOT STREQUAL "")
    message(FATAL_ERROR "RotstoolTargets.cmake requires ROTS_SRC_ROOT")
endif()

# rotstool's commands; also built into the unit tests.
set(ROTSTOOL_COMMAND_SOURCES
    "${ROTS_SRC_ROOT}/tools/rotstool/rotstool_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/path_boundary.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/catalog_objects_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/operational_import_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/operational_import_report.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/operational_preflight.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/operational_publish.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/import_outcome.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/import_roots.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/input_name.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/player_import_report.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/player_snapshot_reader.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/players_import_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/fixture_spec_parser.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/fixture_character_maker.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/fixture_lib_writer.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/fixtures_write_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/legacy_list_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/legacy_restore_command.cpp"
    "${ROTS_SRC_ROOT}/tools/rotstool/private_publication.cpp"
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
    RotS::equipment_ratings
    RotS::json
    RotS::legacy_archive
    RotS::legacy_player_codec
    RotS::outcome
    RotS::persistence_codec
    RotS::persistence_dto
    RotS::staff_codecs
    RotS::storage_fs
    RotS::storage_keys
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
    rots_color_palette
    rots_diagnostic_log
    rots_dice
    rots_domain_ids
    rots_equipment_ratings
    rots_json
    rots_legacy_archive
    rots_legacy_player_codec
    rots_outcome
    rots_persistence_codec
    rots_persistence_dto
    rots_staff_codecs
    rots_storage_fs
    rots_storage_keys
    rots_storage_ports
    rots_text_formatting
    rots_world_catalog
    rots_world_codecs
)
if(TARGET rots_codegen)
    list(APPEND ROTSTOOL_ALLOWED_TARGETS rots_codegen)
endif()

# Standalone offline CLI tool; intentionally excludes src/ from its include paths.
add_executable(rotstool
    "${ROTS_SRC_ROOT}/tools/rotstool/main.cpp"
    ${ROTSTOOL_COMMAND_SOURCES}
)
target_include_directories(rotstool PRIVATE
    "${ROTS_SRC_ROOT}/tools/rotstool"
)
if(NOT MSVC)
    target_compile_options(rotstool PRIVATE
        -w
        -g
    )
endif()
target_link_libraries(rotstool PRIVATE ${ROTSTOOL_LIBRARIES})
if(TARGET rots_codegen)
    target_link_libraries(rotstool PRIVATE rots_codegen)
endif()
if(DEFINED ROTS_BIN_DIR AND NOT ROTS_BIN_DIR STREQUAL "")
    set_target_properties(rotstool PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${ROTS_BIN_DIR}"
    )
endif()

# Call at the end of the top-level CMakeLists.txt so late target mutations cannot bypass guards.
function(rots_verify_rotstool_guards src_root)
    rots_guard_binary(rotstool "harness|net|character_repository" "${src_root}")
    rots_guard_allowlist(rotstool "${ROTSTOOL_ALLOWED_TARGETS}" "")
    if(BUILD_TESTING)
        rots_check_symbols(rotstool "rotstool::run_rotstool(" "run_the_game(,init_socket(,rots_net::,shape_center(,harness::")
    endif()
endfunction()
