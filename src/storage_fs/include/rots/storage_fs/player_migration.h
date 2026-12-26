#ifndef ROTS_STORAGE_FS_PLAYER_MIGRATION_H
#define ROTS_STORAGE_FS_PLAYER_MIGRATION_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/snapshot_file.h"
#include <cstddef>

namespace rots::storage_fs {

// Diagnostic for an input rejection. Never includes names, paths or record bytes.
struct MigrationIssue {
    // Why an input was rejected.
    enum class Reason {
        NONE, // Success or a destination failure described by StoreError.
        DUPLICATE_KEY, // A later input repeats a source path.
        INVALID_RECORD, // Unsupported data, a lossy round trip or a player ID that is too high.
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

// Imports accounts and owned assets for PlayerFiles under an exclusive empty scratch root, with the
// record of the highest player ID for PlayerIdCounter. The record covers every imported character,
// every player those files refer to, and the snapshot's own misc/highest_player_id if it has one. A
// damaged one, or any ID above HIGHEST_PLAYER_ID, refuses the import. Include that file: without it,
// the IDs of deleted characters are unknown and can be given out again. It takes all or nothing;
// plan_player_import holds damaged characters out one by one instead. Open the store with
// KeyRules::GAME_FOLDERS, or one name that Windows reserves fails the import. Unowned, ambiguous or
// malformed inputs fail with CORRUPT_DATA or CONFLICT; an identical completed import changes
// nothing, while a differing destination is CONFLICT and interrupted batches require inspection
// before retry.
// Historical .migration.json sidecars stay opaque byte-for-byte backups. Optional out_issue is
// reset on every call, pointing to the referring account when a character file is missing.
[[nodiscard]] storage_ports::StoreStatus migrate_players(AtomicFileStore& scratch,
    const std::vector<SnapshotFile>& snapshot, MigrationIssue* out_issue = nullptr);

} // namespace rots::storage_fs

#endif
