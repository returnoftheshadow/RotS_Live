#ifndef ROTS_CLASS_CATALOG_RACE_TRAITS_H
#define ROTS_CLASS_CATALOG_RACE_TRAITS_H

namespace rots::class_catalog {

// Race numbers as saved on a character.
inline constexpr int RACE_GOD = 0;
inline constexpr int RACE_HUMAN = 1;
inline constexpr int RACE_DWARF = 2;
inline constexpr int RACE_WOOD_ELF = 3;
inline constexpr int RACE_HOBBIT = 4;
inline constexpr int RACE_HIGH_ELF = 5;
inline constexpr int RACE_BEORNING = 6;
inline constexpr int RACE_URUK_HAI = 11;
inline constexpr int RACE_HARAD = 12;
inline constexpr int RACE_ORC = 13;
inline constexpr int RACE_EASTERLING = 14;
inline constexpr int RACE_URUK_LHUTH = 15;
inline constexpr int RACE_UNDEAD = 16;
inline constexpr int RACE_OLOG_HAI = 17;
inline constexpr int RACE_HARADRIM = 18;
inline constexpr int RACE_TROLL = 20;

// Sex numbers as saved on a character.
inline constexpr int SEX_NEUTRAL = 0;
inline constexpr int SEX_MALE = 1;
inline constexpr int SEX_FEMALE = 2;

// Skill numbers of the languages characters speak. The common language is no skill.
inline constexpr int LANGUAGE_COMMON = 0;
inline constexpr int LANGUAGE_ANIMAL = 121;
inline constexpr int LANGUAGE_HUMAN = 122;
inline constexpr int LANGUAGE_ORC = 123;

// Body numbers of players as saved on a character.
inline constexpr int BODY_HUMANOID = 1;
inline constexpr int BODY_BEAR = 15;

// Racial adjustments applied to each of a character's six base abilities.
struct AbilityModifiers {
    int strength = 0; // Racial adjustment to physical strength.
    int intelligence = 0; // Racial adjustment to arcane intelligence.
    int will = 0; // Racial adjustment to mental willpower.
    int dexterity = 0; // Racial adjustment to physical agility.
    int constitution = 0; // Racial adjustment to endurance and health.
    int learning = 0; // Racial adjustment to practice-session learning rate.

    // Returns the signed sum of all six racial ability adjustments.
    [[nodiscard]] constexpr int total() const
    {
        return strength + intelligence + will + dexterity + constitution + learning;
    }
};

// Returns the racial ability modifiers for race, or all zeros if race is unknown.
[[nodiscard]] AbilityModifiers ability_modifiers(int race);

// Returns the baseline weight in hundredths of a pound for race and sex, or 15000 if race is
// unknown.
[[nodiscard]] int base_weight(int race, int sex);

// Returns the baseline height in centimetres for race and sex, or 200 if race is unknown.
[[nodiscard]] int base_height(int race, int sex);

// Returns the baseline perception score for race before mystic levels, or 0 if race is unknown.
[[nodiscard]] int base_perception(int race);

// Returns the racial bonus to maximum movement points for race, or 0 if race is unknown.
[[nodiscard]] int move_bonus(int race);

// Returns the native LANGUAGE_* skill number for race, or LANGUAGE_COMMON if race is unknown.
[[nodiscard]] int spoken_language(int race);

// Returns the player BODY_* identifier for race (BODY_HUMANOID for unknown races).
[[nodiscard]] int player_body_type(int race);

} // namespace rots::class_catalog

#endif
