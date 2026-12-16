#pragma once
#include "rots/domain_ids/domain_ids.h"
#include "rots/storage_fs/atomic_file_store.h"
#include <cstddef>

namespace rots::storage_fs {
// A trusted offline export. The source key is a logical lib-relative path with '/'
// separators. It is never passed to a native file API, even for Windows device names.
struct SnapshotFile {
    std::string key; // Original path including the account or legacy character bucket.
    std::string bytes; // Complete original file, potentially sensitive.
};

// Diagnostic for an input rejection. Never includes names, paths or record bytes.
struct MigrationIssue {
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
    Reason reason = Reason::None; // Input failure category.
};

// Import a complete set of accounts and owned assets into an exclusive empty scratch root.
// A legacy character must be assigned to exactly one roster. Unowned, ambiguous or
// malformed inputs abort the whole import. An identical completed import is a no-op.
// Historical .migration.json sidecars are opaque backups, copied byte-for-byte without parsing.
// Inspect interrupted batches before retrying. Roll back by retaining the untouched source.
// Optional out_issue is reset on every call. A missing file points to the referring account.
[[nodiscard]] storage_ports::StoreStatus migrate_players(AtomicFileStore& scratch, const std::vector<SnapshotFile>& snapshot, MigrationIssue* out_issue = nullptr);

// Reserve one ID by advancing the imported high-water mark before returning. The host
// must serialize all users of the tree. Never reset or reconstruct the counter on open.
// Failed publication or cleanup can burn an ID. Inspect recovery before resuming.
[[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> allocate_player_id(AtomicFileStore& scratch);
} // namespace rots::storage_fs
