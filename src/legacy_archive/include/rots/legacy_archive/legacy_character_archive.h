#ifndef ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H
#define ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Archives retired legacy character files into write-once bundles under <root>/<ARCHIVE_ROOT_NAME>/
// and copies bundles back without modifying the archive. Assumes offline or single-writer access
// for each character path. Owner-only permission clamping applies on POSIX hosts only.
namespace legacy_archive {

// Directory name under the game lib root that stores archived legacy character bundles.
inline constexpr std::string_view ARCHIVE_ROOT_NAME = "legacy_archive";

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

// Result of moving a character's legacy files into a reserved archive bundle.
struct ArchivedBundle {
    // Path to the populated bundle directory.
    std::filesystem::path bundle_dir;
    // Unique bundle identifier; format matches ReservedBundle::bundle_id.
    std::string bundle_id;
    // Files currently remaining inside the bundle after move or partial rollback.
    std::vector<ArchivedFile> moved_files;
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
};

// Outcome of backing up an account copy's files before they are replaced or deleted.
struct AccountBackupResult {
    // Unique backup directory name (replaced-account-<backed_up_at>-<idnum>[-<seq>]).
    std::string backup_id;
    // Full path to the created write-once backup directory under <root>/<ARCHIVE_ROOT_NAME>/.
    std::filesystem::path backup_dir;
    // Destination paths copied into backup_dir.
    std::vector<std::filesystem::path> backed_up_files;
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

// Reserves a fresh write-once bundle directory; resets out_reserved first.
// Negative migrated_at and idnum values are clamped to 0. The bundle ID is unique across all
// archive folders for character_name.
[[nodiscard]] bool reserve_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, long migrated_at, long idnum,
    ReservedBundle& out_reserved, std::string& out_error_message);

// Removes an unused reserved bundle directory; leaves populated directories intact.
// Appends unexpected cleanup errors to *out_error_message when non-null.
void release_reserved_bundle(ReservedBundle& in_out_reserved,
    std::string* out_error_message = nullptr);

// Moves existing legacy files into in_out_reserved's bundle directory. On failure, rolls back
// moved files and leaves any unrestored entries in out_archived.moved_files (empty means
// rollback completed cleanly). On true return, out_error_message may contain non-fatal
// permission or timestamp warnings.
[[nodiscard]] bool archive_files(ReservedBundle& in_out_reserved, const LegacyFileSet& sources,
    ArchivedBundle& out_archived, std::string& out_error_message);

// Moves remaining legacy files into an existing non-symlink bundle directory.
// Refuses symlinks, unsafe filenames, or a file that bundle_dir already holds, escaped or not.
// Callers must pass an internally managed bundle_dir and bundle_id. On failure, rolls back
// only files moved by this call and leaves any unrestored entries in out_archived.moved_files.
// On true return, out_error_message may contain non-fatal permission or timestamp warnings.
[[nodiscard]] bool archive_remaining_files_into_bundle(
    const std::filesystem::path& bundle_dir, std::string_view bundle_id,
    const LegacyFileSet& sources, ArchivedBundle& out_archived,
    std::string& out_error_message);

// Undoes archive_files() by moving archived files back to their original paths. On partial
// failure, leaves unrestored entries in in_out_archived.moved_files and the bundle directory
// intact, populates out_error_message, and returns false. On true return, out_error_message
// may contain non-fatal cleanup or metadata warnings.
[[nodiscard]] bool rollback_archived_bundle(
    ArchivedBundle& in_out_archived, std::string& out_error_message);

// Lists archived bundles for character_name ordered numerically by timestamp, idnum, and seq.
// Skips empty directories, replaced-account-* backups, non-matching bundle names, and bundle-level
// symlinks; returns false if a bundle contains a symlink or symlinked subdirectory, or if an
// archive ancestor is a symlink.
[[nodiscard]] bool list_bundles(const std::filesystem::path& root_directory,
    std::string_view character_name, std::vector<BundleSummary>& out_bundles,
    std::string& out_error_message);

// Copies archived files from bundle_id back into live legacy directories while keeping the
// archive intact; verifies archived basenames match character_name and refuses duplicate decoded
// targets, symlinks (including archive/live ancestors), existing live files, or a bundle ID found
// in both of the character's folders. On true return, out_error_message may contain non-fatal
// permission or timestamp warnings.
[[nodiscard]] bool restore_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, std::string_view bundle_id,
    RestoreResult& out_result, std::string& out_error_message);

// Copies existing regular non-symlink account-copy files into a write-once directory named by
// AccountBackupResult::backup_id under character_archive_directory(). Negative backed_up_at and
// idnum values are clamped to 0. Skips missing or empty paths; leaves out_result empty (creating no
// directory) if no source file exists. Returns false on non-regular/symlink entries, unsafe
// filenames, or duplicate encoded filenames. On failure, removes copied files and the empty backup
// directory. On true return, out_error_message may contain non-fatal permission or timestamp
// warnings.
[[nodiscard]] bool backup_replaced_account_files(const std::filesystem::path& root_directory,
    std::string_view character_name, long backed_up_at, long idnum,
    const std::vector<std::filesystem::path>& source_files,
    AccountBackupResult& out_result, std::string& out_error_message);

// Deletes a backup whose originals are all still in place, and resets in_out_backup. Returns
// false, keeping in_out_backup, if a file or the directory could not be removed.
[[nodiscard]] bool discard_account_backup(
    AccountBackupResult& in_out_backup, std::string& out_error_message);

} // namespace legacy_archive

#endif // ROTS_LEGACY_ARCHIVE_LEGACY_CHARACTER_ARCHIVE_H
