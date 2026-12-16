#pragma once

#include "rots/bit_flags/bit_flags.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/player_reference.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One item in saved order, shared by vaults, inventory and follower gear.
struct ObjectRecord {
    // Signed adjustment applied to one attribute.
    struct Affect {
        std::int32_t location = 0; // Attribute code.
        std::int32_t modifier = 0; // Applied change.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

    // One occupied enchantment slot.
    struct Enchantment {
        std::int32_t type = 0; // Effect code.
        std::int32_t alignment = 0; // Required alignment.
        std::int32_t amount = 0; // Signed effect strength.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

    domain_ids::ObjVnum prototype { 0 }; // Authored item number.
    std::array<std::int32_t, 5> values { }; // Type-specific values in wire order.
    bit_flags::BitFlags extra_flags = 0; // Item attributes.
    bit_flags::BitFlags bitvector = 0; // Effects while worn.
    std::int32_t weight = 0; // Weight at save time.
    std::int32_t timer = 0; // Remaining decay ticks.
    std::int32_t wear_position = 0; // Slot or encoded nesting.
    PlayerReference loaded_by { domain_ids::PersistentId { 0u } }; // Loading player or legacy code.
    std::int32_t version = 0; // Prototype revision.
    std::vector<Affect> affects = std::vector<Affect>(2); // Attribute slots in saved order.
    std::vector<Enchantment> enchants; // Occupied slots only.
    std::string source_element { }; // Exact source token for matching edits within this document.
};

} // namespace rots::persistence_dto
