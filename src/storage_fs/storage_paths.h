#ifndef ROTS_STORAGE_FS_STORAGE_PATHS_H
#define ROTS_STORAGE_FS_STORAGE_PATHS_H

#include "rots/storage_fs/atomic_file_store.h"
#include <system_error>

namespace rots::storage_fs::detail {

// Identifies a batch step in failure diagnostics by position, so no user name, path or
// content is logged.
struct Operation {
    diagnostic_log::DiagnosticLogger* logger = nullptr; // Optional synchronous failure sink.
    std::size_t item = 1; // One-based position in the batch or listing, 1 for a single resource.
    bool allow_missing = false; // An ordinary lookup can miss without reporting an error.

    // Log action, reason and the platform code, then return reason. Logs nothing without a
    // logger or for an allowed miss. action must be a fixed label holding no user data.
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
[[nodiscard]] storage_ports::StoreStatus check_root(const std::filesystem::path& root);

// Return true if key names a regular file under a validated root, false if it is absent.
// With out_created, creates missing owner-only parents and appends each to it for rollback;
// without it a missing parent is NOT_FOUND.
[[nodiscard]] storage_ports::StoreResult<bool> inspect(const std::filesystem::path& root,
    const std::filesystem::path& key, Operation operation,
    std::vector<CreatedParent>* out_created = nullptr);

// Return the directory beside target that holds its prepared and original files during a commit.
[[nodiscard]] std::filesystem::path reservation_path(const std::filesystem::path& target);

} // namespace rots::storage_fs::detail

#endif
