#ifndef ROTS_CHARACTER_CREATION_MAXIMUM_POOLS_H
#define ROTS_CHARACTER_CREATION_MAXIMUM_POOLS_H

#include "rots/class_catalog/profession_points.h"

namespace rots::character_creation {

// A new highest mini-level gives one more permanent hit point when its draw, from 0 up to 1, is at
// least this.
inline constexpr double HIT_POINT_DRAW = 0.98;

// Character attributes and progression values used to derive maximum resource pools.
struct PoolSources {
    int race = 0; // RACE_* identifier from race_traits.h.
    int level = 0; // Whole level; only the first 30 count toward hit points.
    int mini_level = 0; // Hundredths of a level; only the first 3000 count toward hit points.
    int constitution = 0; // Effective constitution score affecting hit points and movement.
    int intelligence = 0; // Effective intelligence score affecting mana.
    int will = 0; // Effective will score affecting mana.
    int base_hit = 0; // Permanent base hit points before constitution and profession scaling.
    int base_mana = 0; // Permanent base mana before mental abilities and mage levels.
    int base_move = 0; // Permanent base movement before constitution, ranger, and racial bonuses.
    int mage_level = 0; // Attained levels in the mage profession, contributing to mana.
    int ranger_level = 0; // Attained levels in the ranger profession, contributing to movement.
    int stealth_knowledge = 0; // Knowledge percentage in stealth, which reduces hit points.
    int travelling_knowledge = 0; // Knowledge percentage in travelling, which raises movement.
    bool is_defender = false; // Whether the character holds the defending specialization.
    class_catalog::ProfessionPoints::Split points { }; // Points per profession; none negative.
};

// Maximum hit points, mana, and movement a character can hold.
struct MaximumPools {
    int hit = 0; // Maximum hit-point capacity, floored at 10.
    int mana = 0; // Maximum mana-point capacity.
    int move = 0; // Maximum movement-point capacity.
};

// Returns the maximum hit, mana, and movement pools derived from sources, excluding direct
// additions from equipment or affects to a pool maximum itself.
[[nodiscard]] MaximumPools maximum_pools(const PoolSources& sources);

} // namespace rots::character_creation

#endif
