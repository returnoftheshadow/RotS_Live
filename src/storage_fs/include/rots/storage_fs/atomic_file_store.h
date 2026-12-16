#pragma once

#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <filesystem>
#include <string>
#include <vector>

namespace rots::storage_fs {

// Mode bits for published files. The host must provision group ownership and ACLs.
enum class FileAccess {
    Private, // Owner read and write (0600).
    Preserve, // Preserve existing access bits, private for a new file.
    GroupReadWrite // Owner and group read and write (0660).
};

// Explicit opt-ins for shared world files, registration and archival.
struct WriteOptions {
    FileAccess access = FileAccess::Private; // Applied before publication.
    bool create_parents = false; // Create missing private parents during preparation.
    bool create_only = false; // Refuse to overwrite an existing archive.
};

// An immediate child of the requested directory.
struct DirectoryEntry {
    std::filesystem::path key; // Relative to the store root.
    bool directory = false; // False for a regular file.
};

// Observations only. Even a complete-looking backup may contain partial bytes.
struct Reservation {
    std::filesystem::path key; // Affected target, potentially sensitive.
    bool empty = false; // No entries at all, including unknown ones.
    bool target = false; // A regular target exists.
    bool backup = false; // An old file exists.
    bool replacement = false; // A new file exists.
};

// Binary file storage under an existing absolute lib root. The host owns the tree
// exclusively during operations and keeps the logger alive for this store's lifetime.
// Use a physical root with trusted parents and private inherited permissions (including
// Windows ACLs). Keys use printable ASCII components without reserved device names,
// wildcards, ~, trailing dots or spaces, or the .rots-txn- prefix. Parents must exist by default.
// Symbolic links are rejected. Replacing a regular file leaves other hard links intact.
class AtomicFileStore final : public storage_ports::TransactionCoordinator {
public:
    // Root validation occurs on each operation. Construction never creates directories.
    AtomicFileStore(std::filesystem::path lib_root, diagnostic_log::DiagnosticLogger& logger);
    AtomicFileStore(const AtomicFileStore&) = delete;
    AtomicFileStore& operator=(const AtomicFileStore&) = delete;

    // Return all bytes, including embedded zeros, or NotFound for a missing file.
    [[nodiscard]] storage_ports::StoreResult<std::string> read(const std::filesystem::path& key) const;
    // Read the exact key as staged in this store's open batch, falling back to
    // committed bytes. An erase reads as NotFound. Ordinary reads stay isolated.
    [[nodiscard]] storage_ports::StoreResult<std::string> read_for_update(const storage_ports::TransactionGuard& batch, const std::filesystem::path& key) const;
    // Atomically replace one file or create it. See published() for cleanup errors.
    [[nodiscard]] storage_ports::StoreStatus replace(const std::filesystem::path& key, std::string bytes, WriteOptions options = { });
    // Stage owned bytes for a guard from this instance. Invalid keys, ASCII case
    // aliases and ancestor or descendant conflicts abort the whole batch.
    [[nodiscard]] storage_ports::StoreStatus stage(storage_ports::TransactionGuard& batch,
        const std::filesystem::path& key, std::string bytes, WriteOptions options = { });
    // Remove an existing file at publication. Use a create-only write in the same batch to archive it.
    [[nodiscard]] storage_ports::StoreStatus stage_erase(storage_ports::TransactionGuard& batch, const std::filesystem::path& key);
    // Reserve a key already observed absent under exclusive access. Reject any other
    // stage of that target in this batch, without creating or deleting a file.
    [[nodiscard]] storage_ports::StoreStatus reserve_absent(storage_ports::TransactionGuard& batch, const std::filesystem::path& key);
    // List sorted immediate children, excluding reservations. An empty path selects the root.
    [[nodiscard]] storage_ports::StoreResult<std::vector<DirectoryEntry>> list(const std::filesystem::path& directory = { }) const;
    // Inspect sibling reservations without following links or changing files. Call under exclusive access.
    [[nodiscard]] storage_ports::StoreResult<std::vector<Reservation>> inspect_recovery(const std::filesystem::path& directory = { }) const;
    // After operator inspection, release only an empty reservation for this target. Never replay writes.
    [[nodiscard]] storage_ports::StoreStatus release_empty_reservation(const std::filesystem::path& key);
    // The guard borrows this store. Readers can observe intermediate states between
    // atomic renames. Publication failures trigger rollback attempts. Cleanup can fail
    // after all writes succeed. Check published() and StoreError before retrying.
    [[nodiscard]] storage_ports::StoreResult<std::unique_ptr<storage_ports::TransactionGuard>> begin_write() override;

private:
    std::filesystem::path root; // Absolute caller-selected data directory.
    diagnostic_log::DiagnosticLogger& diagnostics; // Borrowed synchronous failure sink.
};

} // namespace rots::storage_fs
