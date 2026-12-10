#ifndef ACCOUNT_MANAGEMENT_MIGRATION_H
#define ACCOUNT_MANAGEMENT_MIGRATION_H

#include "account_management_types.h"

namespace account {

// Migrates a character's legacy files into account-native storage under account_name.
// Populates *migration when non-null; returns false and sets error_message on failure.
bool migrate_legacy_character_by_name(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Loads a character's migration snapshot into *migration (must be non-null).
// Returns false and sets error_message if the snapshot cannot be read or parsed.
bool read_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Ensures the character has an account-native file, migrating legacy files if absent.
// Returns true without modifying *migration when an account-native file already exists.
bool ensure_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Restores a character's legacy files from migration.
// Fails if migration does not match expected_account_name and expected_character_name.
bool restore_character_migration(const std::string& root_directory, const std::string& expected_account_name, const std::string& expected_character_name, const CharacterMigrationData& migration, std::string* error_message = nullptr);

// Removes legacy runtime support files for a migrated character.
// Fails if migration does not match expected_account_name and expected_character_name.
bool clear_character_runtime_support_files_for_account_play(const std::string& root_directory, const std::string& expected_account_name, const std::string& expected_character_name, const CharacterMigrationData& migration, std::string* error_message = nullptr);

// Refreshes a linked character's account-native files from its legacy files.
// Succeeds with an empty *migration when the character is not linked to any account.
bool refresh_linked_character_snapshot(const std::string& root_directory, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

} // namespace account

#endif
