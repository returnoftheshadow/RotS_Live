#include "account_management_migration.h"

#include "account_management_assets.h"
#include "account_management_filesystem.h"
#include "account_management_legacy_conversion.h"
#include "account_management_storage.h"

#include <cstdio>

namespace account {

namespace {
    // Stages, verifies, archives legacy originals into a write-once bundle, and cleans up any
    // transitional snapshot file for a character whose account link already exists.
    bool migrate_legacy_character_files_internal(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& player_file_path, const std::string& stale_flat_player_file_path, const std::string& object_file_path, const std::string& exploits_file_path, long migrated_at, CharacterMigrationData* migration, std::string* error_message)
    {
        StagedLegacyMigration staged;
        if (!stage_and_verify_legacy_migration(root_directory, account_name, character_name,
                player_file_path, stale_flat_player_file_path, object_file_path, exploits_file_path,
                migrated_at, staged, error_message)) {
            return false;
        }

        bool archive_rolled_back_cleanly = true;
        if (!finalize_staged_legacy_migration(root_directory, account_name, character_name, staged, error_message, &archive_rolled_back_cleanly)) {
            if (archive_rolled_back_cleanly && legacy_originals_are_intact(staged)) {
                roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
            } else {
                std::fprintf(stderr,
                    "SYSERR: Keeping account-native files for '%s' (account '%s') because archive rollback did not complete.\n",
                    character_name.c_str(), account_name.c_str());
                const std::string fallback_note = retire_remaining_legacy_files_for_retained_link(
                    root_directory, account_name, character_name, migrated_at, staged);
                if (error_message != nullptr && !fallback_note.empty()) {
                    *error_message += fallback_note;
                }
            }
            return false;
        }

        if (migration) {
            *migration = staged.snapshot;
        }

        return true;
    }
} // namespace

bool migrate_legacy_character_by_name(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message)
{
    std::string player_file_path;
    if (!resolve_legacy_player_file_path(root_directory, character_name, &player_file_path, error_message))
        return false;

    std::string stale_flat_player_file_path;
    const std::string canonical_player_file_path = legacy_player_file_path(root_directory, character_name);
    if (player_file_path != canonical_player_file_path && path_exists(canonical_player_file_path))
        stale_flat_player_file_path = canonical_player_file_path;

    return migrate_legacy_character_files_internal(root_directory, account_name, character_name,
        player_file_path,
        stale_flat_player_file_path,
        legacy_object_file_path(root_directory, character_name),
        legacy_exploits_file_path(root_directory, character_name),
        migrated_at, migration, error_message);
}

bool ensure_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message)
{
    bool account_character_exists = false;
    if (!inspect_account_character_file(root_directory, account_name, character_name, &account_character_exists, error_message))
        return false;
    if (account_character_exists)
        return true;

    return migrate_legacy_character_by_name(root_directory, account_name, character_name, migrated_at, migration, error_message);
}

} // namespace account
