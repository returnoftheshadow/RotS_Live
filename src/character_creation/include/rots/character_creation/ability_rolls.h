#ifndef ROTS_CHARACTER_CREATION_ABILITY_ROLLS_H
#define ROTS_CHARACTER_CREATION_ABILITY_ROLLS_H

#include "rots/class_catalog/profession_points.h"
#include "rots/dice/random_source.h"

namespace rots::character_creation {

// The lowest and highest sum six ability rolls can have.
inline constexpr int MIN_ABILITY_SUM = 18;
inline constexpr int MAX_ABILITY_SUM = 108;

// The sums accepted for six ability rolls, before the race changes them.
struct AbilitySumRange {
    int lowest; // The lowest accepted sum.
    int highest; // The highest accepted sum.
};

// The sums accepted for a new character.
inline constexpr AbilitySumRange CREATION_ABILITY_SUMS { 80, 85 };

// A character's six permanent abilities.
struct BaseAbilities {
    int strength = 0;
    int intelligence = 0;
    int will = 0;
    int dexterity = 0;
    int constitution = 0;
    int learning = 0;
};

// Returns how strongly a split of profession points favours hit points: 200 times the square root
// of the weighted points, rounded down. Warrior points count three times and ranger points twice;
// mage points count nothing, and an Orc's weighted points count four sevenths.
[[nodiscard]] int hit_point_coefficient(
    const class_catalog::ProfessionPoints::Split& points, int race);

// Rolls the six abilities and gives the higher rolls to the abilities the stronger professions
// use. Each ability is its roll plus one plus the race's modifier, and at least 1.
//
// points may exceed the creation budget, but none may be negative. sums must have lowest no higher
// than highest and include a sum from MIN_ABILITY_SUM to MAX_ABILITY_SUM; with any other range the
// rolls never stop.
//
// Draws one value for each profession that still has equals after it, then 24 dice per attempt
// until the sum is in range.
[[nodiscard]] BaseAbilities roll_base_abilities(dice::RandomSource& random,
    const class_catalog::ProfessionPoints::Split& points, int race, AbilitySumRange sums);

} // namespace rots::character_creation

#endif
