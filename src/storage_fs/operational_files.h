#ifndef ROTS_STORAGE_FS_OPERATIONAL_FILES_H
#define ROTS_STORAGE_FS_OPERATIONAL_FILES_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rots/storage_fs/atomic_file_store.h"
#include <algorithm>

namespace rots::storage_fs::detail {

// Read committed bytes only. Preserve filesystem errors and treat a rejected document as corrupt.
template <class Records, class Decode>
[[nodiscard]] storage_ports::StoreResult<Records> load_records(const AtomicFileStore& files,
    const std::filesystem::path& key, std::size_t max_bytes, Decode decode)
{
    using Response = storage_ports::StoreResult<Records>;
    const std::size_t limit = std::min(max_bytes, persistence_codec::MAX_JSON_BYTES);
    const storage_ports::StoreResult<std::string> bytes = files.read_bounded(key, limit);
    if (!bytes) {
        return Response::failure(*bytes.error());
    }

    const persistence_codec::Result<Records> decoded = decode(*bytes.value());
    if (!decoded) {
        return Response::failure(storage_ports::StoreError::CORRUPT_DATA);
    }
    return Response::success(*decoded.value());
}

// Invalidate earlier stages as well when a key, record or projection cannot be saved.
[[nodiscard]] inline storage_ports::StoreStatus invalid_save(storage_ports::TransactionGuard& batch)
{
    batch.abort();
    return storage_ports::StoreStatus::failure(storage_ports::StoreError::INVALID_ARGUMENT);
}

// Stage owned JSON in the caller's batch. Leave publication to the caller.
template <class Records, class Encode>
[[nodiscard]] storage_ports::StoreStatus stage_records(AtomicFileStore& files,
    storage_ports::TransactionGuard& batch, const std::filesystem::path& key,
    const Records& records, std::size_t max_bytes, WriteOptions options, Encode encode)
{
    const std::size_t limit = std::min(max_bytes, persistence_codec::MAX_JSON_BYTES);
    const persistence_codec::Result<std::string> encoded = encode(records, limit);
    const std::string* bytes = encoded.value();
    if (!bytes || bytes->size() > limit) {
        return invalid_save(batch);
    }
    return files.stage(batch, key, *bytes, options);
}

} // namespace rots::storage_fs::detail

#endif
