#ifndef ROTS_STORAGE_FS_WORLD_FILES_H
#define ROTS_STORAGE_FS_WORLD_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/world_definition_store.h"

namespace rots::storage_fs {

// Read and stage edits to an exclusively controlled world tree under a lib root.
class WorldFiles final : public storage_ports::WorldDefinitionStore {
public:
    // Select the index set for every format in this instance.
    enum class Index {
        STANDARD, // index
        MINI, // index.min
        NEW // index.new
    };

    // Keep storage and the sink alive for the adapter and its batches.
    // The sink receives validated relative file names and zero-based byte
    // offsets. Keep it private when reading an offline snapshot.
    WorldFiles(AtomicFileStore& storage, diagnostic_log::DiagnosticLogger& logger,
        Index selection = Index::STANDARD)
        : files(storage)
        , diagnostics(logger)
        , selected(selection)
    {
    }
    // Read validated file names in authored order, including nonnumeric names.
    // A missing terminator, an invalid or repeated name, or an empty index is CORRUPT_DATA.
    // Only the shop index may be empty.
    [[nodiscard]] storage_ports::StoreResult<std::vector<DocumentKey>> index(
        Format format) const override;
    // Read one complete document, including unindexed files.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::WorldDocument> load(
        const DocumentKey& key) const override;
    // Stage a same-format edit only against matching original bytes. Any error aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch,
        const DocumentKey& key, const persistence_dto::WorldDocument& document) override;

private:
    AtomicFileStore& files; // Borrowed root and transaction owner.
    diagnostic_log::DiagnosticLogger& diagnostics; // Borrowed sink for read failures.
    const Index selected; // Which index file index() reads for every format.
};

} // namespace rots::storage_fs

#endif
