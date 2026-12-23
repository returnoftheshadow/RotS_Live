#ifndef ROTS_CHARACTER_CREATION_SKILL_KNOWLEDGE_H
#define ROTS_CHARACTER_CREATION_SKILL_KNOWLEDGE_H

namespace rots::character_creation {

// Knowledge of a fully learned skill, as a percentage.
inline constexpr int FULL_KNOWLEDGE = 100;

// One skill, the practice put into it, and what decides how far that practice goes.
struct PracticedSkill {
    int skill = 0; // Skill number.
    int practices = 0; // Practice sessions spent on the skill.
    int mastery_practices = 0; // Practice sessions spent on weapon mastery.
    int profession = 0; // Owning profession, a PROFESSION_ number.
    int level = 0; // The skill's level in that profession.
    int difficulty = 0; // Twice the sessions full knowledge takes at best; 0 counts as 10.
    int coefficient = 0; // The character's coefficient in that profession, 1000 for the general one.
};

// Returns how well practice alone teaches the skill, as the server stores it in one byte. A
// percentage below 0 wraps, so -5 is 251. A character far too weak in the profession gets one.
[[nodiscard]] int knowledge_percent(const PracticedSkill& practiced);

// Returns whether skill is a language that race knows fully without practice.
[[nodiscard]] bool is_native_language(int race, int skill);

// Returns the knowledge a player of race has in a skill they have not learned, usually 0.
[[nodiscard]] int starter_knowledge(int race, int skill);

} // namespace rots::character_creation

#endif
