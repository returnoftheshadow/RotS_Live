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

// Coefficient per profession (PROFESSION_MAGE to PROFESSION_WARRIOR); slot 0 is ignored.
using ProfessionCoefficients = std::array<int, class_catalog::PROFESSION_WARRIOR + 1>;

// Rolls whether reaching level raises one permanent ability for a character of race with current
// six-ability total ability_sum, weighted by coefficients. Draws nothing through level 6 or when
// the adjusted ability sum is already at the cap; otherwise draws once for whether a rise occurs
// and a second time only if it does.
[[nodiscard]] RaisedAbility roll_stat_rise(dice::RandomSource& random, int level, int ability_sum,
    int race, const ProfessionCoefficients& coefficients);

} // namespace rots::character_creation

#endif
