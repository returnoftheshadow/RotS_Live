#ifndef ROTS_CHARACTER_CREATION_STAT_RISE_H
#define ROTS_CHARACTER_CREATION_STAT_RISE_H

#include "rots/class_catalog/profession_points.h"
#include "rots/dice/random_source.h"

#include <array>

namespace rots::character_creation {

// The permanent ability a level-up raises by one, if any.
enum class RaisedAbility {
    NONE, // No ability rises.
    STRENGTH, // Strength rises.
    DEXTERITY, // Dexterity rises.
    WILL, // Will rises.
    INTELLIGENCE, // Intelligence rises.
    CONSTITUTION, // Constitution rises.
    LEARNING // Learning ability rises.
};

// Coefficient per profession, PROFESSION_MAGE to PROFESSION_WARRIOR; slot 0 is not read.
using ProfessionCoefficients = std::array<int, class_catalog::PROFESSION_WARRIOR + 1>;

// Rolls whether reaching level raises an ability of a character of race whose six permanent
// abilities add up to ability_sum. Up to level 6, or when the abilities are already as high as they
// may get, nothing is drawn. Otherwise one draw decides whether an ability rises, and a second,
// made only then, picks it. The strongest profession favours its own ability.
[[nodiscard]] RaisedAbility roll_stat_rise(dice::RandomSource& random, int level, int ability_sum,
    int race, const ProfessionCoefficients& coefficients);

} // namespace rots::character_creation

#endif
