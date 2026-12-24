#ifndef ROTS_CHARACTER_CREATION_CHARACTER_PROGRESSION_H
#define ROTS_CHARACTER_CREATION_CHARACTER_PROGRESSION_H

#include "rots/class_catalog/skill_catalog.h"
#include "rots/dice/random_source.h"
#include "rots/persistence_dto/character_record.h"

#include <array>

namespace rots::character_creation {

// Knowledge percentages indexed by skill slot (0 to MAX_SKILLS - 1), each from 0 to 255 as the
// server stores it: a value below 0 has wrapped.
using SkillKnowledge = std::array<int, class_catalog::MAX_SKILLS>;

// Derived pool caps and combat attributes for an unequipped, unaffected character.
struct DerivedMaximums {
    int max_hit = 0; // Maximum hit-point capacity.
    int max_mana = 0; // Maximum mana-point capacity.
    int max_move = 0; // Maximum movement-point capacity.
    int energy_regen = 0; // Unarmed energy regeneration rate.
    int perception = 0; // Base perception score before equipment or affects.
    int willpower = 0; // Base willpower score before equipment or affects.
};

// Advances an unequipped, unaffected character to target_level, updating experience, abilities,
// profession levels, practice sessions, and derived stats using random.
// Precondition: base ability scores are stored in in_out_character.rolled_abilities.
// Leaves in_out_character unchanged when target_level is at or below the current level or requires
// no additional experience.
void advance_to_level(persistence_dto::CharacterRecord& in_out_character, int target_level,
    dice::RandomSource& random);

// Returns the computed knowledge percentage for every skill slot of character.
[[nodiscard]] SkillKnowledge compute_knowledge(const persistence_dto::CharacterRecord& character);

// Computes derived pool maximums, energy regeneration, perception, and willpower for an
// unequipped, unaffected character using the provided skill knowledge table.
[[nodiscard]] DerivedMaximums compute_derived_maximums(
    const persistence_dto::CharacterRecord& character, const SkillKnowledge& knowledge);

// Updates in_out_character's spoken language from its race and returns its skill knowledge.
[[nodiscard]] SkillKnowledge recalculate_skills(persistence_dto::CharacterRecord& in_out_character);

// Recomputes derived maximums and naked stats onto in_out_character, clamping current hit, mana,
// and move down to the computed maximums. Returns the computed maximums.
DerivedMaximums apply_derived_maximums(
    persistence_dto::CharacterRecord& in_out_character, const SkillKnowledge& knowledge);

} // namespace rots::character_creation

#endif
