#ifndef ACCOUNT_MANAGEMENT_MIGRATION_H
#define ACCOUNT_MANAGEMENT_MIGRATION_H

#include "account_management_types.h"

namespace account {

// Converts a character's legacy player, object, and exploit files into account-native JSON under
// account_name, verifies each written file against the parsed source, and retires the originals.
// Populates *migration when non-null; returns false with error_message on failure.
bool migrate_legacy_character_by_name(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Loads a character's transitional migration snapshot into *migration. If the on-disk snapshot
// still carries legacy player bytes, rewrites it without player_file. Returns false if migration
// is null or the file cannot be read or parsed.
bool read_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Ensures the character has an account-native character file: returns true without modifying
// *migration if one already exists, otherwise runs migrate_legacy_character_by_name.
bool ensure_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Writes legacy player, object, and exploit files back from migration after verifying that
// migration matches expected_account_name and expected_character_name.
bool restore_character_migration(const std::string& root_directory, const std::string& expected_account_name, const std::string& expected_character_name, const CharacterMigrationData& migration, std::string* error_message = nullptr);

// Removes stale legacy object and exploit files for migration.character_name after verifying that
// migration matches expected_account_name and expected_character_name.
bool clear_character_runtime_support_files_for_account_play(const std::string& root_directory, const std::string& expected_account_name, const std::string& expected_character_name, const CharacterMigrationData& migration, std::string* error_message = nullptr);

// Re-migrates a linked character from its legacy files into its owning account, preserving
// existing account-native exploit history if no legacy exploit file is present. Succeeds with an
// empty *migration when the character is not linked to any account.
bool refresh_linked_character_snapshot(const std::string& root_directory, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

} // namespace account

#endif
