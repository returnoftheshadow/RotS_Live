#pragma once

#include "rots/storage_fs/atomic_file_store.h"
#include <system_error>

namespace rots::storage_fs::detail {

// Keep diagnostics independent of user names, paths and file contents. Items are one-based.
struct Operation {
    diagnostic_log::DiagnosticLogger* logger = nullptr; // Optional synchronous failure sink.
    std::size_t item = 1; // Staging order, or the single resource being inspected.
    bool allow_missing = false; // An ordinary lookup can miss without reporting an error.

    // Report a fixed operation label and the platform code when available.
    storage_ports::StoreError failure(const char* action, storage_ports::StoreError reason, std::error_code error = { }) const noexcept;
};

// One parent owned by this batch, with the operation that created it.
struct CreatedParent {
    std::filesystem::path path; // Empty directory to remove on failure.
    Operation operation; // Original write position for cleanup diagnostics.
};

// Restrict access while retaining the parent's inherited group selection.
[[nodiscard]] std::error_code restrict_directory(const std::filesystem::path& directory);

// Reject device, traversal and reservation aliases before any native lookup.
[[nodiscard]] bool valid_key(const std::filesystem::path& key);
// Validate the absolute root one component at a time.
[[nodiscard]] storage_ports::StoreStatus check_root(const std::filesystem::path& root);
// Check parents and a regular file under a validated root. An absent leaf returns false.
// Only a caller providing a rollback list may create private parent directories.
[[nodiscard]] storage_ports::StoreResult<bool> inspect(const std::filesystem::path& root, const std::filesystem::path& key,
    Operation operation, std::vector<CreatedParent>* created = nullptr);
// Use exactly the same sibling name during commit and restart inspection.
[[nodiscard]] std::filesystem::path reservation_path(const std::filesystem::path& target);

} // namespace rots::storage_fs::detail
