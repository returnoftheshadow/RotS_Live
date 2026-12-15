#pragma once

#include "rots/persistence_dto/world_document.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Access authored documents by their original file keys.
class WorldDefinitionStore {
public:
    // The seven legacy file families.
    enum class Format {
        Rooms, // wld
        Mobiles, // mob
        Objects, // obj
        Zones, // zon
        Shops, // shp
        Scripts, // scr
        Mudlle // mdl
    };
    // Preserve the original index token, including named files sharing a zone.
    struct DocumentKey {
        Format format = Format::Rooms; // Selects the definition family.
        std::string entry; // Opaque index entry owned by the caller.
    };
    virtual ~WorldDefinitionStore() = default;
    // Enumerate every entry in source order.
    [[nodiscard]] virtual StoreResult<std::vector<DocumentKey>> index(Format format) const = 0;
    // Load the named document with original bytes intact.
    [[nodiscard]] virtual StoreResult<persistence_dto::WorldDocument> load(const DocumentKey& key) const = 0;
    // Stage a replacement. A document from a different family is invalid.
    [[nodiscard]] virtual StoreStatus save(TransactionGuard& batch, const DocumentKey& key, const persistence_dto::WorldDocument& document) = 0;
};

} // namespace rots::storage_ports
