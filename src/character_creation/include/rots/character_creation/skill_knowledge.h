#ifndef ROTS_CHARACTER_CREATION_SKILL_KNOWLEDGE_H
#define ROTS_CHARACTER_CREATION_SKILL_KNOWLEDGE_H

namespace rots::character_creation {

// Knowledge of a fully learned skill, as a percentage.
inline constexpr int FULL_KNOWLEDGE = 100;

// Inputs describing a character's practice and aptitude for a single skill.
struct PracticedSkill {
    int skill = 0; // Canonical skill slot index from skill_catalog.h.
    int practices = 0; // Practice sessions spent directly on this skill.
    int mastery_practices = 0; // Practice sessions spent on weapon mastery.
    int profession = 0; // Owning PROFESSION_* number for this skill.
    int level = 0; // Minimum profession level associated with this skill.
    int difficulty = 0; // Practice-difficulty divisor (0 is treated as 10).
    int coefficient = 0; // Character's effective coefficient in profession (1000 for general).
};

// Returns the knowledge percentage (0 to 255, matching unsigned 8-bit wraparound) earned from
// practice alone; negative computed percentages wrap modulo 256.
[[nodiscard]] int knowledge_percent(const PracticedSkill& practiced);

// Returns whether skill is a language that race knows fully without practice.
[[nodiscard]] bool is_native_language(int race, int skill);

// Returns the baseline racial knowledge percentage for an unpracticed skill, or 0 if none.
[[nodiscard]] int starter_knowledge(int race, int skill);

} // namespace rots::character_creation

#endif
