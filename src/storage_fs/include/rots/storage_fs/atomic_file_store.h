#pragma once

#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <filesystem>
#include <string>

namespace rots::storage_fs {

// Binary file storage under an existing absolute lib root. The host owns the tree
// exclusively during operations and keeps the logger alive for this store's lifetime.
// Use a physical root with trusted parents and private inherited permissions (including
// Windows ACLs). Keys use printable ASCII components without reserved device names,
// wildcards, ~, trailing dots or spaces, or the .rots-txn- prefix. Parents must exist.
// Symbolic links are rejected. Replacing a regular file leaves other hard links intact.
class AtomicFileStore final : public storage_ports::TransactionCoordinator {
public:
    // Root validation occurs on each operation. Construction never creates directories.
    AtomicFileStore(std::filesystem::path lib_root, diagnostic_log::DiagnosticLogger& logger);
    AtomicFileStore(const AtomicFileStore&) = delete;
    AtomicFileStore& operator=(const AtomicFileStore&) = delete;

    // Return all bytes, including embedded zeros, or NotFound for a missing file.
    [[nodiscard]] storage_ports::StoreResult<std::string> read(const std::filesystem::path& key) const;
    // Atomically replace one file or create it. See published() for cleanup errors.
    [[nodiscard]] storage_ports::StoreStatus replace(const std::filesystem::path& key, std::string bytes);
    // Stage owned bytes for a guard from this instance. Invalid or duplicate keys abort the batch.
    [[nodiscard]] storage_ports::StoreStatus stage(storage_ports::TransactionGuard& batch,
        const std::filesystem::path& key, std::string bytes);
    // The guard borrows this store. Readers can observe intermediate states between
    // atomic renames. Publication failures trigger rollback attempts. Cleanup can fail
    // after all writes succeed. Check published() and StoreError before retrying.
    [[nodiscard]] storage_ports::StoreResult<std::unique_ptr<storage_ports::TransactionGuard>> begin_write() override;

private:
    std::filesystem::path root; // Absolute caller-selected data directory.
    diagnostic_log::DiagnosticLogger& diagnostics; // Borrowed synchronous failure sink.
};

} // namespace rots::storage_fs
