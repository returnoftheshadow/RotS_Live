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
        // Word the player types (1-19 characters) and the command run in its place.
        std::string keyword;
        std::string command;

        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    // One saved follower and the gear it wore.
    struct Follower {
        domain_ids::MobVnum prototype { 0 }; // Vnum of the follower.
        domain_ids::MobVnum mount { 0 }; // Vnum of its mount; 0 or less when unmounted.

        // Flee threshold and experience when saved; the server does not restore either.
        std::int32_t wimpy = 0;
        std::int32_t experience = 0;

        // Kind of follower: 0 mount or any other, 1 orc friend, 2 tamed, 3 guardian.
        std::int32_t flag_config = 0;

        // Unused fields of the old record, kept for round trips.
        std::int32_t spare1 = 0;
        std::int32_t spare2 = 0;

        std::vector<ObjectRecord> objects; // Gear in saved order.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    std::uint32_t schema_version = 2; // Explicit enchantments from revision two.
    std::int64_t saved_at = 0; // Unix seconds.
    std::int32_t rent_code = 0; // RENT_* reason for the save.
    std::vector<ObjectRecord> objects; // Worn, carried and nested items.

    // Hourly rate behind the rent charged at the next login, and the copper carried. Only rent and
    // idle saves set them; other saves may hold arbitrary values.
    std::int32_t net_cost_per_hour = 0;
    std::int32_t gold = 0;

    std::int32_t item_count = 0; // Header count, independent of flattened records.

    // Unused fields of the old rent header, kept for round trips.
    std::array<std::int32_t, 8> spare { };

    // Last read position per board.
    std::vector<std::int32_t> board_points = std::vector<std::int32_t>(22);

    std::vector<Alias> aliases; // Player-defined commands.
    std::vector<Follower> followers; // Saved companions.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
