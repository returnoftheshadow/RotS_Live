#ifndef ROTS_STORAGE_FS_ATOMIC_FILE_STORE_H
#define ROTS_STORAGE_FS_ATOMIC_FILE_STORE_H

#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/storage_fs/file_issue_sink.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <filesystem>
#include <string>
#include <vector>

namespace rots::storage_fs {

// Mode bits for published files. The host must provision group ownership and ACLs.
enum class FileAccess {
    PRIVATE, // Owner read and write (0600).
    PRESERVE, // Preserve existing access bits, private for a new file.
    GROUP_READ_WRITE // Owner and group read and write (0660).
};

// Which names a store accepts for its files and folders.
enum class KeyRules {
    PORTABLE, // Refuse names that any supported system reserves.
    GAME_FOLDERS // Also accept device names such as "aux", unless this host reserves them.
};

// How one write is published: permissions, parent creation and overwrite policy.
struct WriteOptions {
    FileAccess access = FileAccess::PRIVATE; // Applied before publication.
    // Create missing owner-only parents at commit; otherwise a missing parent fails.
    bool create_parents = false;
    bool create_only = false; // Fail with ALREADY_EXISTS if the target exists at commit.
};

// An immediate child of the requested directory.
struct DirectoryEntry {
    std::filesystem::path key; // Relative to the store root.
    bool directory = false; // False for a regular file.
};

// What one entry of a surveyed folder is.
enum class EntryKind {
    FILE, // A regular file.
    FOLDER, // A real folder.
    LINK, // A symbolic link, wherever it points.
    OTHER, // Something else, such as a device or a pipe.
    RESERVATION, // Left by an unfinished commit. Its key, the target's, cannot be written.
    UNKNOWN // The system would not say.
};

// One entry of a surveyed folder. Its name can be one the store refuses.
struct SurveyedEntry {
    std::filesystem::path key; // Relative to the store root.
    EntryKind kind = EntryKind::UNKNOWN; // Found without following a link.
};

// How to treat scratch directories while listing a bounded inventory.
enum class ReservationPolicy {
    REJECT, // Refuse an unfinished transaction during preflight or normal verification.
    IGNORE // Verify published files while cleanup is known to be pending.
};

// What an unfinished commit left beside one target. A file reported here may hold
// only part of its bytes.
struct Reservation {
    std::filesystem::path key; // Affected target, potentially sensitive.
    bool empty = false; // Holds no files. Only such a reservation can be released.
    bool target = false; // A regular target exists.
    bool backup = false; // A copy or the moved original of the target exists.
    bool replacement = false; // The prepared new bytes exist.
};

// Binary file storage under an existing absolute lib root. The host owns the tree
// exclusively during operations and keeps the logger alive for this store's lifetime.
// Use a physical root with trusted parents and private inherited permissions (including
// Windows ACLs). Keys use printable ASCII components without wildcards, ~, trailing dots or
// spaces, or the .rots-txn- prefix. KeyRules decides about reserved device names. Any other key,
// and any symbolic link in a key's path, fails with INVALID_ARGUMENT. Replacing a regular file leaves
// other hard links intact.
class AtomicFileStore final : public storage_ports::TransactionCoordinator {
public:
    // Root validation is deferred to disk operations, which can fail.
    // Keep the optional synchronous issue sink alive as long as the store and its guards.
    AtomicFileStore(std::filesystem::path lib_root, diagnostic_log::DiagnosticLogger& logger,
        FileIssueSink* sink = nullptr, KeyRules key_rules = KeyRules::PORTABLE);
    AtomicFileStore(const AtomicFileStore&) = delete;
    AtomicFileStore& operator=(const AtomicFileStore&) = delete;

    // The failure sink, for stores that keep their records in this one.
    [[nodiscard]] diagnostic_log::DiagnosticLogger& logger() const noexcept { return diagnostics; }
    // Return all committed bytes, including embedded zeros, or NOT_FOUND for a missing file.
    [[nodiscard]] storage_ports::StoreResult<std::string> read(
        const std::filesystem::path& key) const;
    // Like read, but reject oversized input with CORRUPT_DATA without returning any prefix.
    [[nodiscard]] storage_ports::StoreResult<std::string> read_bounded(
        const std::filesystem::path& key, std::size_t max_bytes) const;
    // Return the bytes staged for this exact key in this store's open batch, or the committed
    // bytes when none are staged. A staged erase is NOT_FOUND. Another store's guard is
    // INVALID_ARGUMENT; a finished or aborted batch is TRANSACTION_CLOSED or ABORTED.
    [[nodiscard]] storage_ports::StoreResult<std::string> read_for_update(
        const storage_ports::TransactionGuard& batch, const std::filesystem::path& key) const;
    // Atomically replace one file or create it. See published() for cleanup errors.
    [[nodiscard]] storage_ports::StoreStatus replace(
        const std::filesystem::path& key, std::string bytes, WriteOptions options = { });
    // Stage owned bytes for a guard from this instance. Invalid keys, ASCII case
    // aliases of a target or of a folder it is in, and ancestor or descendant conflicts
    // abort the whole batch.
    [[nodiscard]] storage_ports::StoreStatus stage(storage_ports::TransactionGuard& batch,
        const std::filesystem::path& key, std::string bytes, WriteOptions options = { });
    // Stage removal of an existing file. A missing file fails the commit with NOT_FOUND.
    // Use a create-only write in the same batch to archive it.
    [[nodiscard]] storage_ports::StoreStatus stage_erase(
        storage_ports::TransactionGuard& batch, const std::filesystem::path& key);
    // Reserve a key already observed absent under exclusive access. Reject any other
    // stage of that target in this batch, without creating or deleting a file.
    [[nodiscard]] storage_ports::StoreStatus reserve_absent(
        storage_ports::TransactionGuard& batch, const std::filesystem::path& key);
    // List sorted immediate children, excluding reservations. An empty path selects the root.
    // A missing directory is NOT_FOUND. One entry with an invalid name or type fails the whole
    // listing.
    [[nodiscard]] storage_ports::StoreResult<std::vector<DirectoryEntry>> list(
        const std::filesystem::path& directory = { }) const;
    // Return every immediate child sorted by key, for a caller that reports what list would refuse.
    // Nothing is left out: hidden entries, links, reservations and names the store refuses are all
    // there. Follows no link. Fails as list does when the directory itself cannot be listed.
    [[nodiscard]] storage_ports::StoreResult<std::vector<SurveyedEntry>> survey(
        const std::filesystem::path& directory = { }) const;
    // Strict inventory for offline snapshots. Reject more than max_children immediate entries
    // with CORRUPT_DATA. Reservations always count toward the limit and normally fail with
    // CONFLICT. ASCII case collisions always fail. Otherwise return the same entries as list.
    [[nodiscard]] storage_ports::StoreResult<std::vector<DirectoryEntry>> list_bounded(
        const std::filesystem::path& directory, std::size_t max_children,
        ReservationPolicy policy = ReservationPolicy::REJECT) const;
    // Return the reservations unfinished commits left in this directory, sorted by target.
    // One holding anything but its own files fails the call with RECOVERY_REQUIRED. Call
    // under exclusive access.
    [[nodiscard]] storage_ports::StoreResult<std::vector<Reservation>> inspect_recovery(
        const std::filesystem::path& directory = { }) const;
    // Remove this target's empty reservation after operator inspection. One that holds files
    // is RECOVERY_REQUIRED; a missing one is NOT_FOUND.
    [[nodiscard]] storage_ports::StoreStatus release_empty_reservation(
        const std::filesystem::path& key);
    // Readers can observe intermediate states between individual file updates. Publication failures
    // trigger rollback attempts. Cleanup can fail after all writes succeed. Check published()
    // and StoreError before retrying.
    [[nodiscard]] storage_ports::StoreResult<std::unique_ptr<storage_ports::TransactionGuard>>
    begin_write() override;

private:
    std::filesystem::path root; // Absolute caller-selected data directory.
    diagnostic_log::DiagnosticLogger& diagnostics; // Borrowed synchronous failure sink.
    FileIssueSink* issues; // Optional borrowed receiver for typed failures.
    KeyRules rules; // Which names every read, listing and write accepts.
};

} // namespace rots::storage_fs

#endif
