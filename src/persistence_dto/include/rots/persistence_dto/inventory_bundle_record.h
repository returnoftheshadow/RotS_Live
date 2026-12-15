#pragma once

#include "rots/persistence_dto/object_record.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Contents of one character's object save.
struct InventoryBundleRecord {
    // One saved command expansion.
    struct Alias {
        std::string keyword; // Trigger.
        std::string command; // Expansion.
    };

    // Companion and its own equipment.
    struct Follower {
        domain_ids::MobVnum prototype { 0 }; // Authored mobile.
        domain_ids::MobVnum mount { 0 }; // Non-positive when unmounted.
        std::vector<ObjectRecord> objects; // Gear in saved order.
    };

    std::uint32_t schema_version = 2; // Explicit enchantments from revision two.
    std::int64_t saved_at = 0; // Unix seconds.
    std::int32_t rent_code = 0; // Reason for saving.
    std::vector<ObjectRecord> objects; // Worn, carried and nested items.
    std::vector<std::int32_t> board_points; // Last read position per board.
    std::vector<Alias> aliases; // Player-defined commands.
    std::vector<Follower> followers; // Saved companions.
};

} // namespace rots::persistence_dto
