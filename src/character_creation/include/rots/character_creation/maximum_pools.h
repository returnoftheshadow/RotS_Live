#ifndef ROTS_CHARACTER_CREATION_MAXIMUM_POOLS_H
#define ROTS_CHARACTER_CREATION_MAXIMUM_POOLS_H

#include "rots/class_catalog/profession_points.h"

namespace rots::character_creation {

// A new highest mini-level gives one more permanent hit point when its draw, from 0 up to 1, is at
// least this.
inline constexpr double HIT_POINT_DRAW = 0.98;

// What a character's maximum hit points, mana and movement follow from.
struct PoolSources {
    int race = 0; // A RACE_ number from race_traits.h.
    int level = 0; // Whole level; only the first 30 count.
    int mini_level = 0; // Hundredths of a level; only the first 3000 count.
    int constitution = 0; // Current constitution.
    int intelligence = 0; // Current intelligence.
    int will = 0; // Current will.
    int base_hit = 0; // Permanent hit points before everything else here.
    int base_mana = 0; // Permanent mana before everything else here.
    int base_move = 0; // Permanent movement before everything else here.
    int mage_level = 0; // Levels in the mage profession.
    int ranger_level = 0; // Levels in the ranger profession.
    int stealth_knowledge = 0; // Knowledge of stealth, which costs hit points.
    int travelling_knowledge = 0; // Knowledge of travelling, which gives movement.
    bool is_defender = false; // Specialized in defending.
    class_catalog::ProfessionPoints::Split points { }; // Points per profession; none negative.
};

// The most hit points, mana and movement a character can have.
struct MaximumPools {
    int hit = 0; // Maximum hit points, at least 10.
    int mana = 0; // Maximum mana.
    int move = 0; // Maximum movement.
};

// Returns the maximums that follow from sources. What equipment or affects add to a maximum itself
// is not included.
[[nodiscard]] MaximumPools maximum_pools(const PoolSources& sources);

} // namespace rots::character_creation

#endif
