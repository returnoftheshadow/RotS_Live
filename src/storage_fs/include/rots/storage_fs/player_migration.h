#pragma once
#include "rots/domain_ids/domain_ids.h"
#include "rots/storage_fs/atomic_file_store.h"

namespace rots::storage_fs {
// A trusted offline export. The source key is a logical lib-relative path with '/'
// separators. It is never passed to a native file API, even for Windows device names.
struct SnapshotFile {
    std::string key; // Original path including the account or legacy character bucket.
    std::string bytes; // Complete original file, potentially sensitive.
};

// Import a complete set of accounts and owned assets into an exclusive empty scratch root.
// A legacy character must be assigned to exactly one roster. Unowned, ambiguous or
// malformed inputs abort the whole import. An identical completed import is a no-op.
// Historical .migration.json sidecars are opaque backups, copied byte-for-byte without parsing.
// Inspect interrupted batches before retrying. Roll back by retaining the untouched source.
[[nodiscard]] storage_ports::StoreStatus migrate_players(AtomicFileStore& scratch, const std::vector<SnapshotFile>& snapshot);

// Reserve one ID by advancing the imported high-water mark before returning. The host
// must serialize all users of the tree. Never reset or reconstruct the counter on open.
// Failed publication or cleanup can burn an ID. Inspect recovery before resuming.
[[nodiscard]] storage_ports::StoreResult<domain_ids::PersistentId> allocate_player_id(AtomicFileStore& scratch);
} // namespace rots::storage_fs
