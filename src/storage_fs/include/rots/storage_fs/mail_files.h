#ifndef ROTS_STORAGE_FS_MAIL_FILES_H
#define ROTS_STORAGE_FS_MAIL_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/mail_store.h"
#include <cstddef>
#include <filesystem>

namespace rots::storage_fs {

// Return an owned relative JSON path, or an empty path for a zero ID or invalid,
// non-normalized delivery name. The name-derived component is reversible and private.
[[nodiscard]] std::filesystem::path mailbox_key(storage_ports::MailStore::Recipient recipient);

// Persist one complete mailbox per positive character ID or normalized name.
// The two namespaces stay separate even when their display names match.
class MailFiles final : public storage_ports::MailStore {
public:
    // Borrow files for the adapter lifetime. Apply max_bytes to committed reads and
    // staged writes, and the supplied publication policy to all writes.
    MailFiles(AtomicFileStore& files, std::size_t max_bytes, WriteOptions options);

    // Return committed mail in stable chronological order. Reject invalid keys with
    // INVALID_ARGUMENT and mismatched, oversized or malformed collections with CORRUPT_DATA.
    [[nodiscard]] storage_ports::StoreResult<Records> load_mailbox(Recipient recipient) const override;

    // Stage owned bytes without committing. An invalid key or a single mismatched
    // letter aborts the caller's open batch. No borrowed name survives the call.
    [[nodiscard]] storage_ports::StoreStatus save_mailbox(storage_ports::TransactionGuard& batch,
        Recipient recipient, const Records& records) override;

private:
    AtomicFileStore& storage; // Caller-owned backend that owns the transaction.
    const std::size_t limit; // File size ceiling in bytes.
    const WriteOptions policy; // Permissions and creation rules for publication.
};

} // namespace rots::storage_fs

#endif
