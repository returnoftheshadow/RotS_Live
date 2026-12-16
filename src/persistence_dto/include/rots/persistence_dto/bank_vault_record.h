#pragma once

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
        std::vector<ObjectRecord> objects; // Item and contents in storage order.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };
    std::int64_t coins = 0; // Account balance in copper.
    std::vector<Slot> slots; // Deposits in withdrawal order.
    std::string source_json; // Original bytes for lossless saves and localized edits.
};

} // namespace rots::persistence_dto
