#pragma once

#include "rots/bit_flags/bit_flags.h"
#include "rots/domain_ids/domain_ids.h"
#include <array>
#include <cstdint>
#include <vector>

namespace rots::persistence_dto {

// One item in saved order, shared by vaults, inventory and follower gear.
struct ObjectRecord {
    // Signed adjustment applied to one attribute.
    struct Affect {
        std::int32_t location = 0; // Attribute code.
        std::int32_t modifier = 0; // Applied change.
    };

    // One occupied enchantment slot.
    struct Enchantment {
        std::int32_t type = 0; // Effect code.
        std::int32_t alignment = 0; // Required alignment.
        std::int32_t amount = 0; // Signed effect strength.
    };

    domain_ids::ObjVnum prototype { 0 }; // Authored item number.
    std::array<std::int32_t, 5> values { }; // Type-specific values in wire order.
    bit_flags::BitFlags extra_flags = 0; // Item attributes.
    bit_flags::BitFlags bitvector = 0; // Effects while worn.
    std::int32_t weight = 0; // Weight at save time.
    std::int32_t timer = 0; // Remaining decay ticks.
    std::int32_t wear_position = 0; // Slot or encoded nesting.
    std::int32_t loaded_by = 0; // Legacy provenance code.
    std::int32_t version = 0; // Prototype revision.
    std::vector<Affect> affects; // Attribute slots in saved order.
    std::vector<Enchantment> enchants; // Occupied slots only.
};

} // namespace rots::persistence_dto
