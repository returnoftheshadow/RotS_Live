#pragma once
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/world_definition_store.h"

namespace rots::storage_fs {

// Read and stage edits to an exclusively controlled world tree under a lib root.
class WorldFiles final : public storage_ports::WorldDefinitionStore {
public:
    // Select the index set for every format in this instance.
    enum class Index {
        Standard, // index
        Mini, // index.min
        New // index.new
    };

    // The caller keeps storage alive for this adapter and its batches.
    explicit WorldFiles(AtomicFileStore& storage, Index selection = Index::Standard)
        : files(storage)
        , selected(selection)
    {
    }
    // Read validated file names in authored order, including nonnumeric names.
    [[nodiscard]] storage_ports::StoreResult<std::vector<DocumentKey>> index(Format format) const override;
    // Read one complete document, including unindexed files.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::WorldDocument> load(const DocumentKey& key) const override;
    // Stage a same-format edit only against matching original bytes. Any error aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch, const DocumentKey& key, const persistence_dto::WorldDocument& document) override;

private:
    AtomicFileStore& files; // Borrowed root and transaction owner.
    Index selected; // Index set shared by all reads.
};

} // namespace rots::storage_fs
