#ifndef ROTS_STORAGE_PORTS_CHARACTER_STORE_H
#define ROTS_STORAGE_PORTS_CHARACTER_STORE_H

#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/storage_ports/character_key.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rots::storage_ports {

// Reads and stages characters and their separately saved inventories.
class CharacterStore {
public:
    // Index fields available without loading inventory.
    struct Summary {
        domain_ids::PersistentId persistent_id { 0u }; // Durable identity.
        std::string name; // Name at last save.
        std::int32_t level = 0; // Saved roster level.
        std::string owner_email; // Normalized email of the account it is filed under.
    };

    // Disposition of the former character record on deletion.
    enum class Removal {
        ARCHIVE, // Retain a restorable copy.
        ERASE // Discard the saved record.
    };

    virtual ~CharacterStore() = default;
    // Returns the character as last saved.
    [[nodiscard]] virtual StoreResult<persistence_dto::CharacterRecord> load_character(
        CharacterKey key) const = 0;
    // Returns the character's saved items, gold, aliases and companions.
    [[nodiscard]] virtual StoreResult<persistence_dto::InventoryBundleRecord> load_inventory(
        CharacterKey key) const = 0;
    // Stages a character under its recorded name.
    [[nodiscard]] virtual StoreStatus save_character(TransactionGuard& batch,
        std::string_view owner_email, const persistence_dto::CharacterRecord& character) = 0;
    // Stages inventory as the named character's whole saved inventory.
    [[nodiscard]] virtual StoreStatus save_inventory(TransactionGuard& batch, CharacterKey key,
        const persistence_dto::InventoryBundleRecord& inventory) = 0;
    // Stages renamed as the character's record under its new name, and moves everything else saved
    // for it there unchanged: inventory, exploit history and any backup. Fails with CONFLICT when
    // renamed has another ID or anything is saved under its name.
    [[nodiscard]] virtual StoreStatus rename_character(TransactionGuard& batch, CharacterKey key,
        const persistence_dto::CharacterRecord& renamed) = 0;
    // Reserves a roster-only name for removal in this batch; fails if any saved asset or backup
    // exists, or if its absence cannot be established.
    [[nodiscard]] virtual StoreStatus reserve_unsaved(TransactionGuard& batch, CharacterKey key) = 0;
    // Stages removal of the character, its inventory, and its exploit history according to removal.
    [[nodiscard]] virtual StoreStatus delete_character(
        TransactionGuard& batch, CharacterKey key, Removal removal) = 0;
    // Returns a summary of every saved character, or a failure when any cannot be read.
    [[nodiscard]] virtual StoreResult<std::vector<Summary>> scan_summaries() const = 0;
};

} // namespace rots::storage_ports

#endif
