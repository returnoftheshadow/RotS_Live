#pragma once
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
        None, // Success or a destination failure described by StoreError.
        DuplicateKey, // A later input repeats a source path.
        InvalidRecord, // Unsupported data or a lossy round trip.
        InvalidLink, // The account key or asset reference is inconsistent.
        IdentityConflict, // Ownership, player name or persistent identity disagrees.
        AmbiguousVersion, // More than one versioned player file.
        MissingCharacter, // Roster entry without a corresponding player file.
        Unclaimed, // No unique owner consumed this file.
        MissingAccount // The export contains no accounts.
    };
    std::size_t position = 0; // One-based snapshot position, zero for no specific entry.
    Reason reason = Reason::None; // None unless an input caused the failure.
};

// Import a complete set of accounts and owned assets into an exclusive empty scratch root.
// A legacy character must be assigned to exactly one roster. Unowned, ambiguous or
// malformed inputs abort the whole import. An identical completed import changes nothing.
// Historical .migration.json sidecars are opaque backups, copied byte-for-byte without parsing.
// Invalid input is CorruptData or Conflict; a destination that differs from the import is
// Conflict. Inspect interrupted batches before retrying.
// Optional out_issue is reset on every call. A missing file points to the referring account.
[[nodiscard]] storage_ports::StoreStatus migrate_players(AtomicFileStore& scratch,
    const std::vector<SnapshotFile>& snapshot, MigrationIssue* out_issue = nullptr);

// Return a player ID never returned before, above the legacy range and every ID in the
// imported tree. NotFound before migrate_players has completed, Conflict when no ID is left.
// The host must serialize all users of the tree. A failure can use up an ID; inspect
// recovery before resuming.
[[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> allocate_player_id(
    AtomicFileStore& scratch);
} // namespace rots::storage_fs
