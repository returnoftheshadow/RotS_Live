#ifndef ROTS_ROTSTOOL_PRIVATE_PUBLICATION_H
#define ROTS_ROTSTOOL_PRIVATE_PUBLICATION_H

#include "rots/outcome/outcome.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace rotstool::publication {

// Error detail from a staging, boundary, claim, publish, or cleanup step.
// All fields stay free of user data, passwords, hashes, and account identifiers.
struct PublicationError {
    std::string action;   // Fixed operation label.
    std::string reason;   // Sanitized explanation.
    std::error_code code; // Underlying platform error, if any.
};

// Result of rolling back a partial publication or removing staging entries after verification.
struct CleanupReport {
    bool clean = true;        // True only when every owned entry was removed without surprise.
    std::string safe_locator; // Opaque staging locator, free of account identifiers.
    std::vector<std::string> residue; // Safe descriptions of entries left for manual inspection.
    bool staging_left = false; // The staging directory was not proven removed.
    bool output_left = false; // A published file of this run could not be removed.
    bool output_not_ours = false; // A published path no longer proves to hold this run's file.
};

// Name prefix of a staging directory whose command does not document one of its own.
inline constexpr std::string_view DEFAULT_STAGE_PREFIX = ".rots-stage-";

// PublicationError::action when a published path no longer holds this run's staged file.
inline constexpr std::string_view READBACK_REPLACED = "readback_replaced";

// Injectable filesystem boundary using non-throwing std::filesystem operations by default.
// Virtual methods let tests inject late collisions, unsupported links, replacement before
// rollback, write/close failures, and post-verification cleanup failures.
class PublicationOps {
  public:
    virtual ~PublicationOps() = default;

    // Create one directory without replacing an existing entry. Returns true only when created.
    [[nodiscard]] virtual bool create_directory(const std::filesystem::path &path,
                                                std::error_code &out_error) const noexcept;
    // Apply permissions to path.
    virtual void set_permissions(const std::filesystem::path &path, std::filesystem::perms mode,
                                 std::error_code &out_error) const noexcept;
    // Inspect path without following a trailing symbolic link.
    [[nodiscard]] virtual std::filesystem::file_status
    symlink_status(const std::filesystem::path &path, std::error_code &out_error) const noexcept;
    // Create link_path as a hard link to target without replacing any existing entry.
    virtual void create_hard_link(const std::filesystem::path &target,
                                  const std::filesystem::path &link_path,
                                  std::error_code &out_error) const noexcept;
    // Return true when first and second refer to the same directory entry target.
    [[nodiscard]] virtual bool equivalent(const std::filesystem::path &first,
                                          const std::filesystem::path &second,
                                          std::error_code &out_error) const noexcept;
    // Remove one regular file or empty directory. Returns true when removed.
    [[nodiscard]] virtual bool remove(const std::filesystem::path &path,
                                      std::error_code &out_error) const noexcept;
    // Return true when directory exists and contains no entries.
    [[nodiscard]] virtual bool is_empty_directory(const std::filesystem::path &path,
                                                  std::error_code &out_error) const noexcept;
    // Write bytes to a new or truncated file, flush and close it, and apply mode.
    [[nodiscard]] virtual bool write_regular_file(const std::filesystem::path &path,
                                                  std::string_view bytes,
                                                  std::filesystem::perms mode,
                                                  std::error_code &out_error) const noexcept;
    // Read all bytes from a regular file.
    [[nodiscard]] virtual bool read_regular_file(const std::filesystem::path &path,
                                                 std::string &out_bytes,
                                                 std::error_code &out_error) const noexcept;
    // Return immediate directory entries sorted lexicographically by filename.
    [[nodiscard]] virtual bool
    list_directory(const std::filesystem::path &directory,
                   std::vector<std::filesystem::directory_entry> &out_entries,
                   std::error_code &out_error) const noexcept;

    // Default process-wide implementation backed by standard C++ filesystem and streams.
    static const PublicationOps &system();
};

// Returns true when name is one non-empty path component without separators, backslashes, NUL,
// ".", or "..".
[[nodiscard]] bool is_safe_single_name(std::string_view name) noexcept;

// Returns true when relative_path is non-empty, relative, and every component is safe.
[[nodiscard]] bool is_safe_relative_path(const std::filesystem::path &relative_path) noexcept;

// Resolves boundary_dir to an absolute path once without following symbolic links, validates
// every prefix component is a real directory, rejects unknown permissions and group/world
// writable non-sticky boundary directories, and optionally enforces owner-only permissions.
[[nodiscard]] rots::outcome::Outcome<std::filesystem::path, PublicationError>
validate_directory_boundary(const std::filesystem::path &boundary_dir, const PublicationOps &ops,
                            bool require_owner_only = false);

// Formats a safe stderr warning after verified publication when staging cleanup leaves residue.
[[nodiscard]] std::string format_cleanup_warning(std::string_view command_prefix,
                                                 const CleanupReport &report);

// Formats safe manual recovery guidance after a failed publication whose rollback left residue.
[[nodiscard]] std::string format_recovery_advice(const CleanupReport &report);

// Owns one private staging directory under a validated destination parent plus the manifest of
// staged regular files, claimed directories, and hard-linked published files.
//
// Intended sequence:
//   1. PrivateStaging staging; staging.reserve(parent_dir, ops)
//   2. stage_file(...) or prepare_file(...) + write/close + seal_file(...)
//   3. optionally claim_directory(...) for new destination directories
//   4. publish_file(...) for each staged file (no replacement)
//   5. verify readback while staging links remain in place
//   6. cleanup_staging() on verified success, or rollback() on any failure
class PrivateStaging {
  public:
    PrivateStaging() = default;
    PrivateStaging(const PrivateStaging &) = delete;
    PrivateStaging &operator=(const PrivateStaging &) = delete;
    PrivateStaging(PrivateStaging &&other) noexcept;
    PrivateStaging &operator=(PrivateStaging &&other) noexcept;
    ~PrivateStaging();

    // Reserves a fresh owner-only staging directory directly under parent_dir (same filesystem
    // as destination), named name_prefix plus random digits. Fails closed if create_directory
    // returns false even with clear error_code.
    [[nodiscard]] rots::outcome::Outcome<std::monostate, PublicationError>
    reserve(const std::filesystem::path& parent_dir, const PublicationOps& ops,
        std::string_view name_prefix = DEFAULT_STAGE_PREFIX);

    // Opaque name of the staging directory (contains no account identifiers).
    [[nodiscard]] std::string_view safe_locator() const noexcept { return locator; }
    // Full path of the private staging directory.
    [[nodiscard]] const std::filesystem::path &directory() const noexcept { return staging_dir; }

    // Registers an unpublished single-component file inside the staging directory and returns its
    // path so callers (such as streaming HTML export) can write and close it directly.
    // Call seal_file() after closing before calling publish_file().
    [[nodiscard]] rots::outcome::Outcome<std::filesystem::path, PublicationError>
    prepare_file(std::string_view staged_name);

    // Restricts an already-closed regular staged file to owner read/write (0600) and marks it
    // ready for publication.
    [[nodiscard]] rots::outcome::Outcome<std::filesystem::path, PublicationError>
    seal_file(std::string_view staged_name);

    // Writes bytes to a new staged file, flushes and closes it, restricts it to 0600, and marks
    // it ready for publication.
    [[nodiscard]] rots::outcome::Outcome<std::filesystem::path, PublicationError>
    stage_file(std::string_view staged_name, std::string_view bytes);

    // Exclusively creates one new directory via create_directory (requiring true return even if
    // error_code is clear), restricts it to owner-only (0700), and records it for rollback.
    [[nodiscard]] rots::outcome::Outcome<std::monostate, PublicationError>
    claim_directory(const std::filesystem::path &path);

    // Tracks an already-created empty parent directory (created by this run before staging was
    // reserved, such as accounts/ or accounts/<bucket>/) so rollback removes it if still empty.
    // If removal fails or the directory is no longer empty, rollback stops walking upward without
    // reporting residue because another concurrent writer may have populated the shared parent.
    void adopt_created_directory(const std::filesystem::path &path);

    // Hard-links a sealed staged file onto final_path without replacement and records the pair
    // for identity-checked rollback.
    [[nodiscard]] rots::outcome::Outcome<std::monostate, PublicationError>
    publish_file(std::string_view staged_name, const std::filesystem::path &final_path);

    // Returns the bytes at final_path, once it is proven to still be the staged file that
    // publish_file() linked there. Fails with action READBACK_REPLACED when it is not.
    [[nodiscard]] rots::outcome::Outcome<std::string, PublicationError>
    read_back(const std::filesystem::path& final_path) const;

    // Safely rolls back only entries proven to belong to this run:
    //   - rejects symlinks with symlink_status
    //   - verifies each published file still matches its staged file via equivalent
    //   - removes owned regular files in reverse order
    //   - removes created directories in reverse order only if real and empty
    // Stops on unexpected entries, replacements, or errors and records safe residue.
    [[nodiscard]] CleanupReport rollback();

    // After verified readback, removes only the private staging links and staging directory,
    // preserving all published links. Reports safe residue if any staging removal fails.
    [[nodiscard]] CleanupReport cleanup_staging();

  private:
    struct StagedFile {
        std::string name;           // Opaque single component inside staging_dir.
        std::filesystem::path path; // Full path inside staging_dir.
        bool sealed = false;        // True once closed and restricted to owner read/write.
    };

    struct PublishedLink {
        std::filesystem::path staged_path; // Matching staged entry retained until verification.
        std::filesystem::path final_path;  // Published destination path.
        std::size_t ordinal = 0;           // One-based publish order for safe residue reporting.
    };

    [[nodiscard]] StagedFile *find_staged(std::string_view name) noexcept;
    [[nodiscard]] bool remove_staged_and_staging_dir(CleanupReport &in_out_report);

    const PublicationOps *ops = nullptr; // Borrowed filesystem interface for this staging lifetime.
    std::filesystem::path staging_dir;   // Private owner-only staging directory.
    std::string locator;                 // Opaque basename of staging_dir.
    std::vector<StagedFile> staged_files;                // Files registered in staging_dir.
    std::vector<std::filesystem::path> pre_created_dirs; // Parent dirs adopted before claiming.
    std::vector<std::filesystem::path> claimed_dirs; // Directories exclusively claimed by this run.
    std::vector<PublishedLink> published_links; // Published hard links proven owned by this run.
    bool staging_owned = false;                 // True once reserve() created and owns staging_dir.
    bool finished = false; // True after rollback() or cleanup_staging() has run.
};

} // namespace rotstool::publication

#endif /* ROTS_ROTSTOOL_PRIVATE_PUBLICATION_H */
