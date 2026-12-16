#ifndef ROTS_PERSISTENCE_DTO_BANK_VAULT_RECORD_H
#define ROTS_PERSISTENCE_DTO_BANK_VAULT_RECORD_H

#include "rots/persistence_dto/object_record.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Contents of one account's vault for a single side.
struct BankVaultRecord {
    std::uint32_t schema_version = 1; // Vault record revision.

    // One deposit whose age determines the withdrawal fee.
    struct Slot {
        std::int64_t deposited = 0; // Unix seconds at deposit.

        // The stored item, then its contents; wear_position is the nesting depth, 0 for the item.
        std::vector<ObjectRecord> objects;

        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    std::int64_t coins = 0; // Copper coins held in the vault.
    std::vector<Slot> slots; // Oldest deposit first.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
