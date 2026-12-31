#ifndef ROTS_PERSISTENCE_DTO_INVENTORY_BUNDLE_RECORD_H
#define ROTS_PERSISTENCE_DTO_INVENTORY_BUNDLE_RECORD_H

#include "rots/persistence_dto/object_record.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One character's saved belongings, aliases and followers.
struct InventoryBundleRecord {
    // One saved command expansion.
    struct Alias {
        std::string keyword; // Trigger word typed by the player (1-19 characters).
        std::string command; // Expanded command executed in place of keyword.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    // One saved follower and the gear it wore.
    struct Follower {
        domain_ids::MobVnum prototype { 0 }; // Vnum of the follower.
        domain_ids::MobVnum mount { 0 }; // Vnum of its mount; 0 or less when unmounted.
        std::int32_t wimpy = 0; // Saved flee threshold retained for round-trip compatibility.
        std::int32_t experience = 0; // Saved follower experience retained for round-trip compatibility.

        // Kind of follower: 0 mount or any other, 1 orc friend, 2 tamed, 3 guardian.
        std::int32_t flag_config = 0;

        std::int32_t spare1 = 0; // Reserved legacy field retained for round-trip compatibility.
        std::int32_t spare2 = 0; // Reserved legacy field retained for round-trip compatibility.
        std::vector<ObjectRecord> objects; // Gear in saved order.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    std::uint32_t schema_version = 2; // Inventory JSON revision; revision 2 stores explicit enchantments.
    std::int64_t saved_at = 0; // Unix seconds.
    std::int32_t rent_code = 0; // RENT_* reason for the save.
    std::vector<ObjectRecord> objects; // Worn, carried and nested items.
    std::int32_t net_cost_per_hour = 0; // Hourly rent rate charged on next login; set by rent and idle saves.
    std::int32_t gold = 0; // Copper carried at save time; set by rent and idle saves.
    std::int32_t item_count = 0; // Header count, independent of flattened records.

    // Unused fields of the old rent header, kept for round trips.
    std::array<std::int32_t, 8> spare { };

    // Saved halves of the board read positions, not one position per board: elements 2n and 2n+1
    // are the low and high 16 bits of board n's position, for boards 0 to 10. The positions of
    // boards 11 to 21 are not saved.
    std::vector<std::int32_t> board_points = std::vector<std::int32_t>(22);

    std::vector<Alias> aliases; // Player-defined commands.
    std::vector<Follower> followers; // Saved companions.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
