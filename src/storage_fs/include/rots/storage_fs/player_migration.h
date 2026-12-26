#ifndef ROTS_STORAGE_FS_PLAYER_MIGRATION_H
#define ROTS_STORAGE_FS_PLAYER_MIGRATION_H

#include "rots/domain_ids/domain_ids.h"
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

// Imports accounts and owned assets for PlayerFiles, with a player ID counter, under an exclusive
// empty scratch root. It takes all or nothing; plan_player_import holds damaged characters out one
// by one instead. Open the store with KeyRules::GAME_FOLDERS, or one name that Windows reserves
// fails the import. Unowned, ambiguous or malformed
// inputs fail with CORRUPT_DATA or CONFLICT; an identical completed import changes nothing, while
// a differing destination is CONFLICT and interrupted batches require inspection before retry.
// Historical .migration.json sidecars stay opaque byte-for-byte backups. Optional out_issue is
// reset on every call, pointing to the referring account when a character file is missing.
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
