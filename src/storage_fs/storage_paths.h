#ifndef ROTS_STORAGE_FS_STORAGE_PATHS_H
#define ROTS_STORAGE_FS_STORAGE_PATHS_H

#include "rots/storage_fs/atomic_file_store.h"
#include <system_error>

namespace rots::storage_fs::detail {

// Identifies a filesystem step in failure diagnostics by position, so no user name, path or
// content is logged.
struct Operation {
    diagnostic_log::DiagnosticLogger* logger = nullptr; // Optional synchronous failure sink.
    FileIssueSink* issues = nullptr; // Optional typed observer with the same lifetime.
    FileScope scope = FileScope::SINGLE; // Which operation owns this position.
    std::size_t item = 1; // One-based position or zero for a failure before any item.
    bool lookup = false; // Report NOT_FOUND to callers and the observer, without text logging.

    // Log action, reason and the platform code, then return reason. Logs nothing without a
    // logger or for an allowed miss. action must be a string literal holding no user data.
    storage_ports::StoreError failure(const char* action, storage_ports::StoreError reason,
        std::error_code error = { }) const noexcept;
};

// Report a failure through operation and return it as a failed Response.
template <class Response>
[[nodiscard]] Response report_failure(const Operation& operation, const char* action,
    storage_ports::StoreError reason, std::error_code error = { })
{
    const auto reported = operation.failure(action, reason, error);
    return Response::failure(reported);
}

// One parent owned by this batch, with the operation that created it.
struct CreatedParent {
    std::filesystem::path path; // Empty directory to remove on failure.
    Operation operation; // Original write position for cleanup diagnostics.
};

// Limit directory to its owner, keeping an inherited set-group-ID bit. Returns the platform
// error, empty on success.
[[nodiscard]] std::error_code restrict_directory(const std::filesystem::path& directory);

// True when key meets the key rules on AtomicFileStore.
[[nodiscard]] bool valid_key(const std::filesystem::path& key);

// Succeed when root is an absolute path made only of real directories. A missing part is
// NOT_FOUND; a relative path, a link, '.' or '..' is INVALID_ARGUMENT.
[[nodiscard]] storage_ports::StoreStatus check_root(
    const std::filesystem::path& root, const Operation& operation);

// Return true if key names a regular file under a validated root. Absence returns false
// for write and recovery checks, NOT_FOUND for a lookup.
// With out_created, creates missing owner-only parents and appends each to it for rollback;
// without it a missing parent is NOT_FOUND.
[[nodiscard]] storage_ports::StoreResult<bool> inspect(const std::filesystem::path& root,
    const std::filesystem::path& key, Operation operation,
    std::vector<CreatedParent>* out_created = nullptr);

// Return the directory beside target that holds its prepared and original files during a commit.
[[nodiscard]] std::filesystem::path reservation_path(const std::filesystem::path& target);

// Record that character_key was validated and staged in this store's open batch, so later asset
// writes in the same batch need not re-read and re-decode the staged character JSON.
void mark_validated_character(const AtomicFileStore& store, storage_ports::TransactionGuard& batch,
    const std::filesystem::path& character_key);

// True when character_key was validated and staged in this store's open, unaborted batch.
[[nodiscard]] bool has_validated_character(const AtomicFileStore& store,
    const storage_ports::TransactionGuard& batch, const std::filesystem::path& character_key);

} // namespace rots::storage_fs::detail

#endif
