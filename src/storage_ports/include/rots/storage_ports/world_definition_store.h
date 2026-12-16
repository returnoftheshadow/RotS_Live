#ifndef ROTS_STORAGE_PORTS_WORLD_DEFINITION_STORE_H
#define ROTS_STORAGE_PORTS_WORLD_DEFINITION_STORE_H

#include "rots/persistence_dto/world_document.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string>
#include <vector>

namespace rots::storage_ports {

// Reads and stages world files, each named by its family and index entry.
class WorldDefinitionStore {
public:
    // The file family identifies the codec and index.
    using Format = persistence_dto::WorldFormat;
    // Names one world file by its family and file name.
    struct DocumentKey {
        Format format = Format::ROOMS; // Selects the definition family.
        std::string entry; // File name exactly as the index writes it, such as 20.mob.
    };
    virtual ~WorldDefinitionStore() = default;
    // Returns every entry of the format's index, in index order.
    [[nodiscard]] virtual StoreResult<std::vector<DocumentKey>> index(Format format) const = 0;
    // Returns the decoded file, with its original bytes kept in the document.
    [[nodiscard]] virtual StoreResult<persistence_dto::WorldDocument> load(
        const DocumentKey& key) const = 0;
    // Stages document to replace the file. Returns INVALID_ARGUMENT when document is not of
    // key.format's family.
    [[nodiscard]] virtual StoreStatus save(TransactionGuard& batch, const DocumentKey& key,
        const persistence_dto::WorldDocument& document) = 0;
};

} // namespace rots::storage_ports

#endif
