#ifndef ROTS_PERSISTENCE_DTO_OBJECT_RECORD_H
#define ROTS_PERSISTENCE_DTO_OBJECT_RECORD_H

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
        std::int32_t location = 0; // APPLY_* code of the changed attribute.
        std::int32_t modifier = 0; // Amount applied to location; for APPLY_RESIST, a RESIST_* kind.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    // One occupied enchantment slot.
    struct Enchantment {
        std::int32_t type = 0; // ENCHANT_* code; 1, an offensive bonus, is the only one saved.
        std::int32_t alignment = 0; // Caster's alignment: 0 neutral, 1 good, 2 evil.
        std::int32_t amount = 0; // Signed effect strength.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    domain_ids::ObjVnum prototype { 0 }; // Authored item number.
    std::array<std::int32_t, 5> values { }; // Type-specific values in wire order.
    bit_flags::BitFlags extra_flags = 0; // ITEM_* property bits.
    bit_flags::BitFlags bitvector = 0; // AFF_* bits granted while worn.
    std::int32_t weight = 0; // Hundredths of a pound when saved.
    std::int32_t timer = 0; // Decay ticks left; -1 never decays.

    // Wear slot 0-21, 22 when carried, higher for nesting depth; vaults store the depth alone.
    std::int32_t wear_position = 0;

    // Immortal who loaded the item; 0 when the game made it.
    PlayerReference loaded_by { domain_ids::PersistentId { 0u } };

    std::int32_t version = 0; // Prototype version the item was made or last refreshed from.
    std::vector<Affect> affects = std::vector<Affect>(2); // Attribute slots in saved order.
    std::vector<Enchantment> enchants; // Occupied slots only.
    std::string source_element { }; // This element's JSON as read; empty for a new one.
};

} // namespace rots::persistence_dto

#endif
