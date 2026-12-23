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

// What a race adds to each base ability.
struct AbilityModifiers {
    int strength = 0; // Added to strength.
    int intelligence = 0; // Added to intelligence.
    int will = 0; // Added to will.
    int dexterity = 0; // Added to dexterity.
    int constitution = 0; // Added to constitution.
    int learning = 0; // Added to learning ability.

    // Returns the sum of the six modifiers.
    [[nodiscard]] constexpr int total() const
    {
        return strength + intelligence + will + dexterity + constitution + learning;
    }
};

// Returns race's ability modifiers; all zero for a number no race uses.
[[nodiscard]] AbilityModifiers ability_modifiers(int race);

// Returns the usual weight, in hundredths of a pound, for race and sex. Only females differ.
// A number no race uses weighs 15000 whatever the sex.
[[nodiscard]] int base_weight(int race, int sex);

// Returns the usual height, in centimetres, for race and sex. Only females differ. A number no
// race uses is 200 tall whatever the sex.
[[nodiscard]] int base_height(int race, int sex);

// Returns the perception race gives before mystic levels; 0 for a number no race uses.
[[nodiscard]] int base_perception(int race);

// Returns the movement points race has above other races; 0 for a number no race uses.
[[nodiscard]] int move_bonus(int race);

// Returns the language race speaks; LANGUAGE_COMMON for a number no race uses.
[[nodiscard]] int spoken_language(int race);

// Returns BODY_BEAR for a Beorning and BODY_HUMANOID for any other number.
[[nodiscard]] int player_body_type(int race);

} // namespace rots::class_catalog

#endif
