#pragma once

#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/storage_ports/character_key.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <vector>

namespace rots::storage_ports {

// Persist the character and its separately saved inventory within one write scope.
class CharacterStore {
public:
    // Index fields available without loading inventory.
    struct Summary {
        domain_ids::PersistentId persistent_id { 0u }; // Durable identity.
        std::string name; // Name at last save.
        std::int32_t level = 0; // Saved roster level.
    };

    // Disposition of the former character record on deletion.
    enum class Removal {
        Archive, // Retain a restorable copy.
        Erase // Discard the saved record.
    };

    virtual ~CharacterStore() = default;
    // Load saved values without attaching the character to a world.
    [[nodiscard]] virtual StoreResult<persistence_dto::CharacterRecord> load_character(CharacterKey key) const = 0;
    // Load equipment and saved companions separately.
    [[nodiscard]] virtual StoreResult<persistence_dto::InventoryBundleRecord> load_inventory(CharacterKey key) const = 0;
    // Stage a character under its recorded name.
    [[nodiscard]] virtual StoreStatus save_character(TransactionGuard& batch, std::string_view owner_email, const persistence_dto::CharacterRecord& character) = 0;
    // Stage the named character's equipment.
    [[nodiscard]] virtual StoreStatus save_inventory(TransactionGuard& batch, CharacterKey key, const persistence_dto::InventoryBundleRecord& inventory) = 0;
    // Stage removal of the character and its inventory.
    [[nodiscard]] virtual StoreStatus delete_character(TransactionGuard& batch, CharacterKey key, Removal removal) = 0;
    // Read all index entries or return the scan failure.
    [[nodiscard]] virtual StoreResult<std::vector<Summary>> scan_summaries() const = 0;
};

} // namespace rots::storage_ports
