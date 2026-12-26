#ifndef ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H
#define ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H

#include "rots/outcome/outcome.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Archives retired legacy character files into write-once bundles under <root>/<ARCHIVE_ROOT_NAME>/
// and copies bundles back without modifying the archive. Assumes offline or single-writer access
// for each character path. Owner-only permission clamping applies on POSIX hosts only. Operations
// that move or copy files report non-fatal permission, timestamp, or cleanup warnings in the
// returned result's `warning` field while still succeeding.
namespace legacy_archive {

// Directory name under the game lib root that stores archived legacy character bundles.
inline constexpr std::string_view ARCHIVE_ROOT_NAME = "legacy_archive";

// Categorizes why a legacy archive operation failed.
enum class ArchiveError {
    INVALID_ARGUMENT, // Caller passed an empty, malformed, or unreserved argument.
    UNSAFE_PATH, // Path contains unsafe characters, a symlink, or an unexpected entry.
    CONFLICT, // Target file or bundle already exists or duplicates another entry.
    NOT_FOUND, // Required source file or requested bundle does not exist.
    IO_FAILURE, // Filesystem operation failed before completion.
    ROLLBACK_INCOMPLETE // Operation failed and rollback or copy cleanup left partial state behind.
};

// Source legacy files belonging to one character conversion.
struct LegacyFileSet {
    // Required resolved legacy player file (versioned or flat).
    std::filesystem::path player_file;
    // Optional stale flat player file left beside a versioned player file.
    std::filesystem::path stale_flat_player_file;
    // Optional legacy object file (<root>/plrobjs/<bucket>/<name>.obj).
    std::filesystem::path object_file;
    // Optional legacy exploits file (<root>/exploits/<bucket>/<name>.exploits).
    std::filesystem::path exploits_file;
};

// Handle for a uniquely created, empty archive bundle directory awaiting file moves.
struct ReservedBundle {
    // Path to the reserved bundle directory.
    std::filesystem::path bundle_dir;
    // Unique bundle identifier (<migrated_at>-<idnum>[-<seq>]).
    std::string bundle_id;
    // Normalized lowercase character name that owns this bundle.
    std::string character_name;
    // True while the bundle directory is reserved and not yet finalized or released.
    bool active = false;
};

// Record of one file moved into an archive bundle, supporting exact rollback.
struct ArchivedFile {
    // Original path in players/, plrobjs/, or exploits/ before archiving.
    std::filesystem::path original_path;
    // Destination path inside the archive bundle directory.
    std::filesystem::path archived_path;
};

// Failure details for a legacy archive operation.
struct ArchiveFailure {
    // Failure category guiding caller recovery.
    ArchiveError code = ArchiveError::IO_FAILURE;
    // Human-readable diagnostic explaining what failed.
    std::string message;
    // Files remaining in a bundle after an incomplete move rollback (archive_files,
    // archive_remaining_files_into_bundle, rollback_archived_bundle); empty for copy-cleanup
    // failures (restore_bundle, backup_replaced_account_files) and all other errors.
    std::vector<ArchivedFile> unrestored_files;
};

// Value returned by a fallible archive operation, or the failure that prevented it.
template <class Value>
using ArchiveOutcome = rots::outcome::Outcome<Value, ArchiveFailure>;

// Result of a fallible archive operation that produces no value on success.
using ArchiveStatus = rots::outcome::Outcome<std::monostate, ArchiveFailure>;

// Result of moving a character's legacy files into a reserved archive bundle.
struct ArchivedBundle {
    // Path to the populated bundle directory.
    std::filesystem::path bundle_dir;
    // Unique bundle identifier; format matches ReservedBundle::bundle_id.
    std::string bundle_id;
    // Files moved into the bundle; rollback_archived_bundle() retains any unrestored entries here.
    std::vector<ArchivedFile> moved_files;
    // Non-fatal metadata warning produced on success; empty when clean.
    std::string warning;
};

// Outcome of rolling back an archived bundle to its original live paths.
struct RollbackResult {
    // Non-fatal cleanup or metadata warning produced on success; empty when clean.
    std::string warning;
};

// Summary of one existing archived bundle discovered on disk.
struct BundleSummary {
    // Unique bundle identifier; format matches ReservedBundle::bundle_id.
    std::string bundle_id;
    // Parsed numeric player idnum from bundle_id (0 if it exceeds long range).
    long idnum = 0;
    // Path to the bundle directory.
    std::filesystem::path bundle_dir;
    // Encoded on-disk relative paths inside bundle_dir (e.g., "players/u-con.1.1.42.170000.0").
    std::vector<std::string> relative_files;
};

// Outcome of copying an archived bundle back into live legacy directories.
struct RestoreResult {
    // Unique bundle identifier; format matches ReservedBundle::bundle_id.
    std::string bundle_id;
    // Destination paths written in players/, plrobjs/, and exploits/.
    std::vector<std::filesystem::path> restored_files;
    // Non-fatal metadata warning produced on success; empty when clean.
    std::string warning;
};

// Outcome of backing up an account copy's files before they are replaced or deleted.
struct AccountBackupResult {
    // Unique backup directory name (replaced-account-<backed_up_at>-<idnum>[-<seq>]).
    std::string backup_id;
    // Full path to the created write-once backup directory under <root>/<ARCHIVE_ROOT_NAME>/.
    std::filesystem::path backup_dir;
    // Destination paths copied into backup_dir.
    std::vector<std::filesystem::path> backed_up_files;
    // Non-fatal metadata warning produced on success; empty when clean.
    std::string warning;
};

// Encodes one path segment reversibly so no stored name matches a Windows reserved device name.
[[nodiscard]] std::string encode_portable_segment(std::string_view segment);

// Decodes a path segment previously encoded with encode_portable_segment().
[[nodiscard]] std::string decode_portable_segment(std::string_view encoded_segment);

// Returns <root>/<ARCHIVE_ROOT_NAME>/<bucket>/<encoded_character_name>, where new bundles are
// written. Bundles for com0, lpt0, conin$, and conout$ may also reside in an unescaped folder
// under the same bucket, which lookup and restore operations read alongside this directory.
[[nodiscard]] std::filesystem::path character_archive_directory(
    const std::filesystem::path& root_directory, std::string_view character_name);

// Reserves a fresh write-once bundle directory for character_name. Negative migrated_at and idnum
// values are clamped to 0. The bundle ID is unique across all archive folders for character_name.
[[nodiscard]] ArchiveOutcome<ReservedBundle> reserve_bundle(
    const std::filesystem::path& root_directory, std::string_view character_name,
    long migrated_at, long idnum);

// Removes an unused reserved bundle directory and clears in_out_reserved.active; leaves populated
// directories intact. Returns a failure if cleanup encounters an unexpected filesystem error.
[[nodiscard]] ArchiveStatus release_reserved_bundle(ReservedBundle& in_out_reserved);

// Moves existing legacy files into in_out_reserved's bundle directory and marks in_out_reserved
// inactive while leaving in_out_reserved.bundle_dir and in_out_reserved.bundle_id readable. On
// failure, rolls back moved files and reports any unrestored entries in
// ArchiveFailure::unrestored_files (with code ROLLBACK_INCOMPLETE).
[[nodiscard]] ArchiveOutcome<ArchivedBundle> archive_files(
    ReservedBundle& in_out_reserved, const LegacyFileSet& sources);

// Moves remaining legacy files into an existing non-symlink bundle directory. Refuses symlinks,
// unsafe filenames, or a file that bundle_dir already holds, escaped or not. Callers must pass an
// internally managed bundle_dir and bundle_id. On failure, rolls back only files moved by this
// call and reports any unrestored entries in ArchiveFailure::unrestored_files.
[[nodiscard]] ArchiveOutcome<ArchivedBundle> archive_remaining_files_into_bundle(
    const std::filesystem::path& bundle_dir, std::string_view bundle_id,
    const LegacyFileSet& sources);

// Undoes archive_files() by moving archived files back to their original paths and clearing
// in_out_archived.moved_files. On partial failure, keeps unrestored entries in both
// in_out_archived.moved_files and ArchiveFailure::unrestored_files, leaving the bundle intact.
[[nodiscard]] ArchiveOutcome<RollbackResult> rollback_archived_bundle(
    ArchivedBundle& in_out_archived);

// Lists archived bundles for character_name ordered numerically by timestamp, idnum, and seq.
// Skips empty directories, replaced-account-* backups, non-matching bundle names, and bundle-level
// symlinks; fails if a bundle contains a symlink or symlinked subdirectory, or if an archive
// ancestor is a symlink.
[[nodiscard]] ArchiveOutcome<std::vector<BundleSummary>> list_bundles(
    const std::filesystem::path& root_directory, std::string_view character_name);

// Copies archived files from bundle_id back into live legacy directories while keeping the
// archive intact; verifies archived basenames match character_name and refuses duplicate decoded
// targets, symlinks (including archive/live ancestors), or a bundle ID found in both of the
// character's folders. Refuses while the character has any live player, object or exploits file,
// even one the bundle lacks, because the character would come back with a later save's belongings.
// A live file appears only once it is complete; see find_unfinished_copies() for a stopped restore.
[[nodiscard]] ArchiveOutcome<RestoreResult> restore_bundle(
    const std::filesystem::path& root_directory, std::string_view character_name,
    std::string_view bundle_id);

// Returns the copies that a stopped restore_bundle() left unfinished, in the folders of the
// character's live player, object and exploits files. Each is hidden, so the game skips it, and may
// hold only part of its bytes. The bundle still holds the whole file. Never looks behind a link,
// which restore_bundle() refuses.
[[nodiscard]] ArchiveOutcome<std::vector<std::filesystem::path>> find_unfinished_copies(
    const std::filesystem::path& root_directory, std::string_view character_name);

// Copies existing regular non-symlink account-copy files into a write-once directory named by
// AccountBackupResult::backup_id under character_archive_directory(). Negative backed_up_at and
// idnum values are clamped to 0. Skips missing or empty paths and returns an empty result
// (creating no directory) if no source file exists. Fails on non-regular/symlink entries, unsafe
// filenames, or duplicate encoded filenames, removing any copied files and the empty backup dir.
[[nodiscard]] ArchiveOutcome<AccountBackupResult> backup_replaced_account_files(
    const std::filesystem::path& root_directory, std::string_view character_name,
    long backed_up_at, long idnum, const std::vector<std::filesystem::path>& source_files);

// Returns the character's newest backup directory by the time in its name, or an empty path when
// there is none. Ignores links and files. Of several from the same second, returns the one with the
// highest sequence number, then the highest idnum, then the last path.
[[nodiscard]] ArchiveOutcome<std::filesystem::path> find_newest_account_backup(
    const std::filesystem::path& root_directory, std::string_view character_name);

// Deletes a backup whose originals are all still in place, and resets in_out_backup. Fails,
// keeping in_out_backup, if any file or the directory could not be removed.
[[nodiscard]] ArchiveStatus discard_account_backup(AccountBackupResult& in_out_backup);

} // namespace legacy_archive

#endif // ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H
