#ifndef ROTS_STORAGE_FS_BAN_FILES_H
#define ROTS_STORAGE_FS_BAN_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/ban_store.h"

namespace rots::storage_fs {

// Store the complete site restriction list in badsites.json.
class BanFiles final : public storage_ports::BanStore {
public:
    // Borrow the backend for this adapter's lifetime. Limit each read and write to max_bytes
    // or the format ceiling, whichever is smaller. Use options for each staged replacement.
    BanFiles(AtomicFileStore& files, std::size_t max_bytes, WriteOptions options);

    // Read committed entries oldest first, preserving file order for ties. Missing files return
    // NOT_FOUND. Invalid or oversized documents return CORRUPT_DATA.
    [[nodiscard]] storage_ports::StoreResult<Records> load_bans() const override;
    // Stage every entry oldest first, preserving input order for ties. Invalid or oversized
    // records abort the caller's batch and return INVALID_ARGUMENT.
    [[nodiscard]] storage_ports::StoreStatus save_bans(
        storage_ports::TransactionGuard& batch, const Records& records) override;

private:
    AtomicFileStore& files; // Borrowed coordinator for both reads and staged writes.
    std::size_t max_bytes; // Caller-supplied ceiling for a single document.
    WriteOptions options; // Publication policy copied at construction.
};

} // namespace rots::storage_fs

#endif
