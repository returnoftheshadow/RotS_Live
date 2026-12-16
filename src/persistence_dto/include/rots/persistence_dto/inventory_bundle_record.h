#pragma once

#include "rots/persistence_dto/object_record.h"
#include <array>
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
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

    // Companion and its own equipment.
    struct Follower {
        domain_ids::MobVnum prototype { 0 }; // Authored mobile.
        domain_ids::MobVnum mount { 0 }; // Non-positive when unmounted.
        std::int32_t wimpy = 0; // Flee threshold.
        std::int32_t experience = 0; // Companion experience.
        std::int32_t flag_config = 0; // Companion role.
        std::int32_t spare1 = 0; // Reserved wire value.
        std::int32_t spare2 = 0; // Reserved wire value.
        std::vector<ObjectRecord> objects; // Gear in saved order.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

    std::uint32_t schema_version = 2; // Explicit enchantments from revision two.
    std::int64_t saved_at = 0; // Unix seconds.
    std::int32_t rent_code = 0; // Reason for saving.
    std::vector<ObjectRecord> objects; // Worn, carried and nested items.
    std::int32_t net_cost_per_hour = 0; // Saved rent rate.
    std::int32_t gold = 0; // Gold at save time.
    std::int32_t item_count = 0; // Header count, independent of flattened records.
    std::array<std::int32_t, 8> spare { }; // Reserved rent fields.
    std::vector<std::int32_t> board_points = std::vector<std::int32_t>(22); // Last read position per board.
    std::vector<Alias> aliases; // Player-defined commands.
    std::vector<Follower> followers; // Saved companions.
    std::string source_json; // Original bytes for lossless saves and localized edits.
};

} // namespace rots::persistence_dto
