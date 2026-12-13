#ifndef ACCOUNT_MANAGEMENT_MIGRATION_H
#define ACCOUNT_MANAGEMENT_MIGRATION_H

#include "account_management_types.h"

namespace account {

// Migrates a character's legacy files into account-native storage under account_name.
// Populates *migration when non-null; returns false and sets error_message on failure.
bool migrate_legacy_character_by_name(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);
// Ensures the character has an account-native file, migrating legacy files if absent.
// Returns true without modifying *migration when an account-native file already exists.
bool ensure_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message = nullptr);

} // namespace account

#endif
