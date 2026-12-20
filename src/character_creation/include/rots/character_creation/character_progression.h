#ifndef ROTS_CHARACTER_CREATION_CHARACTER_PROGRESSION_H
#define ROTS_CHARACTER_CREATION_CHARACTER_PROGRESSION_H

#include "rots/class_catalog/skill_catalog.h"
#include "rots/dice/random_source.h"
#include "rots/persistence_dto/character_record.h"

#include <array>

namespace rots::character_creation {

// Knowledge percentages indexed by skill slot (0 to MAX_SKILLS - 1).
using SkillKnowledge = std::array<int, class_catalog::MAX_SKILLS>;

// Derived maximum pools and combat values for an unequipped, unaffected character.
struct DerivedMaximums {
    int max_hit = 0;      // Maximum hit points.
    int max_mana = 0;     // Maximum mana points.
    int max_move = 0;     // Maximum movement points.
    int energy_regen = 0; // Unarmed energy regeneration rate.
    int perception = 0;   // Naked perception score.
    int willpower = 0;    // Naked willpower score.
};

// Returns the experience required to reach whole level (clamped to [0, INT32_MAX] for out-of-range
// levels so library callers cannot trigger signed overflow).
[[nodiscard]] int xp_to_level(int level);

// Advances a level-1 (or higher) character up to target_level using the legacy mini-level,
// level-6 ability reroll, stat-hike, profession-level, and practice-session rules, drawing from
// random in exact legacy order. Assumes an unequipped, unaffected character whose base scores live
// in rolled_abilities. Does nothing if target_level is less than the current level or requires no
// additional experience.
void advance_to_level(persistence_dto::CharacterRecord &in_out_character, int target_level,
                      dice::RandomSource &random);

// Computes each skill's knowledge percentage (0 to 100) from practiced counts, profession
// coefficients, racial languages, and racial starter skills.
[[nodiscard]] SkillKnowledge compute_knowledge(const persistence_dto::CharacterRecord &character);

// Recomputes derived maximum pools, energy regen, perception, and willpower for an unequipped,
// unaffected character using the provided knowledge table.
[[nodiscard]] DerivedMaximums
compute_derived_maximums(const persistence_dto::CharacterRecord &character,
                         const SkillKnowledge &knowledge);

// Updates character's spoken language from its race and returns its knowledge percentages.
[[nodiscard]] SkillKnowledge recalculate_skills(persistence_dto::CharacterRecord &in_out_character);

// Recomputes derived maximums and naked stats onto in_out_character, clamping current hit, mana,
// and move down to the computed maximums. Returns the computed maximums.
DerivedMaximums apply_derived_maximums(persistence_dto::CharacterRecord &in_out_character,
                                       const SkillKnowledge &knowledge);

} // namespace rots::character_creation

#endif
