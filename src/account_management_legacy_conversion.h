#ifndef ACCOUNT_MANAGEMENT_LEGACY_CONVERSION_H
#define ACCOUNT_MANAGEMENT_LEGACY_CONVERSION_H

#include "account_management_types.h"
#include "rots/legacy_archive/legacy_character_archive.h"

#include <filesystem>
#include <string>
#include <string_view>

// The steps that convert a character's legacy files into account storage: find them, write and
// verify the account copies, then archive the originals or roll back. For the account sources;
// other callers use account_management_migration.h.
namespace account {

// Holds verified account-native migration outputs and a reserved archive bundle awaiting move.
struct StagedLegacyMigration {
    // Captured snapshot metadata returned to callers on completion.
    CharacterMigrationData snapshot;
    // Source legacy files to archive after account link commit.
    legacy_archive::LegacyFileSet sources;
    // Whether stale_flat_player_file existed before archiving.
    bool stale_flat_present = false;
    // Player idnum captured during conversion, reused for fallback archive reservations.
    long idnum = 0;
    // Reserved write-once archive bundle directory for this conversion.
    legacy_archive::ReservedBundle reserved_bundle;
    // Populated when a partial archive rollback leaves files stuck in this bundle.
    std::filesystem::path partial_bundle_dir;
    // Bundle ID corresponding to partial_bundle_dir.
    std::string partial_bundle_id;
};

// Sets *out_path to the character's legacy player file, a versioned one before the flat one, or to ""
// when it has none. Returns false, setting *error_message, when that cannot be told: the folder
// cannot be read, or holds more than one version.
bool find_legacy_player_file_path(const std::string& root_directory, const std::string& character_name, std::string* out_path, std::string* error_message);

// Resolves a character's legacy player file, preferring a versioned file over the flat path.
bool resolve_legacy_player_file_path(const std::string& root_directory, const std::string& character_name, std::string* resolved_path, std::string* error_message);

// Obfuscates every email-shaped token inside error_text while preserving paths and OS causes.
std::string obfuscate_account_emails_in_error(std::string_view error_text);

// Returns true if every legacy file still matches the staged presence flags.
// Rollback cleanup is safe only while legacy originals remain intact on disk; once archived,
// the account-native files are the only active copy of the character.
bool legacy_originals_are_intact(const StagedLegacyMigration& staged);

// Rolls back staged account-native outputs only while every legacy original remains intact.
// Deletes the character's account files, so staged must come from
// stage_and_verify_legacy_migration: an empty one counts as intact.
void roll_back_account_native_outputs_if_safe(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    const StagedLegacyMigration& staged);

// Reads legacy files, writes and verifies account-native JSON files, and reserves an archive
// bundle directory without moving or deleting any legacy files. On success the caller must
// finalize, or release the bundle and roll back. On failure the outputs are rolled back, except
// when writing the character file, the first of them, is what failed.
bool stage_and_verify_legacy_migration(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    const std::string& player_file_path, const std::string& stale_flat_player_file_path,
    const std::string& object_file_path, const std::string& exploits_file_path,
    long migrated_at, StagedLegacyMigration& out_staged, std::string* out_error_message);

// Moves staged legacy files into the reserved archive bundle and best-effort cleans up any
// transitional .migration.json sidecar. When out_archive_rolled_back_cleanly is non-null,
// sets it to true iff no moved file remained stuck inside the archive bundle on failure.
bool finalize_staged_legacy_migration(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    StagedLegacyMigration& in_out_staged, std::string* out_error_message,
    bool* out_archive_rolled_back_cleanly = nullptr);

// Fallback for retained-link failures: moves any remaining live legacy player file (and stale
// flat copy or remaining sidecars) aside into a fresh archive bundle so boot indexing cannot
// fail closed on duplicate entries against the retained account-native character.
// Returns early when neither player file exists (boot indexing only reads players/).
// Returns a brief operator-facing summary note to append to error_message.
std::string retire_remaining_legacy_files_for_retained_link(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    long migrated_at, const StagedLegacyMigration& staged);

} // namespace account

#endif
