#ifndef ROTS_CHARACTER_CREATION_ABILITY_ROLLS_H
#define ROTS_CHARACTER_CREATION_ABILITY_ROLLS_H

#include "rots/class_catalog/profession_points.h"
#include "rots/dice/random_source.h"

namespace rots::character_creation {

// The lowest and highest sum six ability rolls can have.
inline constexpr int MIN_ABILITY_SUM = 18;
inline constexpr int MAX_ABILITY_SUM = 108;

// Inclusive bounds on the sum of six raw ability rolls before racial modifiers.
struct AbilitySumRange {
    int lowest = 0; // Minimum accepted sum of the six rolls.
    int highest = 0; // Maximum accepted sum of the six rolls.
};

// The sums accepted for a new character.
inline constexpr AbilitySumRange CREATION_ABILITY_SUMS { 80, 85 };

// A character's six permanent base ability scores.
struct BaseAbilities {
    int strength = 0; // Physical power governing melee combat and carrying capacity.
    int intelligence = 0; // Arcane aptitude governing mana and mage spells.
    int will = 0; // Mental resolve governing willpower, mystic spells, and mana.
    int dexterity = 0; // Agility governing combat speed, energy regeneration, and ranger skills.
    int constitution = 0; // Endurance governing hit points and movement.
    int learning = 0; // Aptitude governing practice sessions earned per level.
};

// Rolls six base abilities, assigning higher rolls to the abilities favored by the character's
// stronger professions, and applies racial modifiers with a floor of 1 per ability.
//
// Preconditions: no entry in points is negative (the split may exceed the creation budget);
// sums must overlap [MIN_ABILITY_SUM, MAX_ABILITY_SUM] or rolling does not terminate.
[[nodiscard]] BaseAbilities roll_base_abilities(dice::RandomSource& random,
    const class_catalog::ProfessionPoints::Split& points, int race, AbilitySumRange sums);

} // namespace rots::character_creation

#endif
