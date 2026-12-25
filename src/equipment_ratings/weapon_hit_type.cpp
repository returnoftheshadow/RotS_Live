#include "rots/equipment_ratings/weapon_hit_type.h"

#include <array>
#include <cstddef>

namespace rots::equipment_ratings {

namespace {

    // By weapon type number. Bows and crossbows, the last two, bludgeon when swung.
    constexpr std::array<int, 15> HIT_TYPES = { HIT_WHIP, HIT_WHIP, HIT_WHIP, HIT_SLASH, HIT_SLASH,
        HIT_FLAIL, HIT_CRUSH, HIT_BLUDGEON, HIT_CLEAVE, HIT_CLEAVE, HIT_SPEAR, HIT_PIERCE,
        HIT_SMITE, HIT_BLUDGEON, HIT_BLUDGEON };

} // namespace

int weapon_hit_type(int weapon_type)
{
    if (weapon_type < 0 || static_cast<std::size_t>(weapon_type) >= HIT_TYPES.size()) {
        return HIT_PLAIN;
    }
    return HIT_TYPES[static_cast<std::size_t>(weapon_type)];
}

} // namespace rots::equipment_ratings
