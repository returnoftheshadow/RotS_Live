#ifndef ROTS_STORAGE_FS_PLAYER_MIGRATION_H
#define ROTS_STORAGE_FS_PLAYER_MIGRATION_H
#include "rots/domain_ids/domain_ids.h"
#include "rots/storage_fs/atomic_file_store.h"
#include <cstddef>

namespace rots::storage_fs {
// One file of a trusted offline export. The key is a lib-relative path with '/' separators
// and may hold names the host file system rejects.
struct SnapshotFile {
    std::string key; // Original path including the account or legacy character bucket.
    std::string bytes; // Complete original file, potentially sensitive.
};

// Diagnostic for an input rejection. Never includes names, paths or record bytes.
struct MigrationIssue {
    // Why an input was rejected.
    enum class Reason {
        NONE, // Success or a destination failure described by StoreError.
        DUPLICATE_KEY, // A later input repeats a source path.
        INVALID_RECORD, // Unsupported data or a lossy round trip.
        INVALID_LINK, // The account key or asset reference is inconsistent.
        IDENTITY_CONFLICT, // Ownership, player name or persistent identity disagrees.
        AMBIGUOUS_VERSION, // More than one versioned player file.
        MISSING_CHARACTER, // Roster entry without a corresponding player file.
        UNCLAIMED, // No unique owner consumed this file.
        MISSING_ACCOUNT // The export contains no accounts.
    };
    std::size_t position = 0; // One-based snapshot position, zero for no specific entry.
    Reason reason = Reason::NONE; // None unless an input caused the failure.
};

// Import a complete set of accounts and owned assets into an exclusive empty scratch root.
// A legacy character must be assigned to exactly one roster. Unowned, ambiguous or
// malformed inputs abort the whole import. An identical completed import changes nothing.
// A published or interrupted import invalidates existing character indexes.
// Historical .migration.json sidecars are opaque backups, copied byte-for-byte without parsing.
// Invalid input is CORRUPT_DATA or CONFLICT; a destination that differs from the import is
// CONFLICT. Inspect interrupted batches before retrying.
// Optional out_issue is reset on every call. A missing file points to the referring account.
[[nodiscard]] storage_ports::StoreStatus migrate_players(AtomicFileStore& scratch,
    const std::vector<SnapshotFile>& snapshot, MigrationIssue* out_issue = nullptr);

// Return a player ID never returned before, above the legacy range and every ID in the
// imported tree. NOT_FOUND before migrate_players has completed, CONFLICT when no ID is left.
// The host must serialize all users of the tree. A failure can use up an ID; inspect
// recovery before resuming.
[[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> allocate_player_id(
    AtomicFileStore& scratch);
} // namespace rots::storage_fs

#endif
