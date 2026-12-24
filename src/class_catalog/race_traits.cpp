#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <array>

namespace rots::class_catalog {

namespace {

    // A female's weight and height as tenths of her race's.
    constexpr int FEMALE_WEIGHT_TENTHS = 8;
    constexpr int FEMALE_HEIGHT_TENTHS = 9;

    // Weight and height for a number no race uses.
    constexpr int UNKNOWN_RACE_WEIGHT = 15000;
    constexpr int UNKNOWN_RACE_HEIGHT = 200;

    // The traits of one race.
    struct RaceTraits {
        int race = 0; // Canonical RACE_* identifier.
        AbilityModifiers modifiers; // Racial adjustments for all six base abilities.
        int weight = 0; // Baseline weight in hundredths of a pound before female scaling.
        int height = 0; // Baseline height in centimetres before female scaling.
        int perception = 0; // Baseline perception before mystic levels.
        int move = 0; // Racial bonus to maximum movement points.
        int language = 0; // Native LANGUAGE_* skill identifier.
    };

    // Baseline trait table for all defined races.
    constexpr std::array<RaceTraits, 16> RACES = { {
        { RACE_GOD, { 0, 0, 0, 0, 0, 0 }, 100000, 200, 0, 0, LANGUAGE_COMMON },
        { RACE_HUMAN, { 0, 0, 0, 0, 0, 0 }, 17000, 180, 30, 0, LANGUAGE_HUMAN },
        { RACE_DWARF, { 2, 0, -2, -3, 4, -1 }, 20000, 130, 0, 0, LANGUAGE_HUMAN },
        { RACE_WOOD_ELF, { -1, 1, 0, 2, -2, 0 }, 12000, 200, 50, 15, LANGUAGE_HUMAN },
        { RACE_HOBBIT, { -3, -1, 0, 2, 2, 0 }, 7000, 110, 30, 0, LANGUAGE_HUMAN },
        { RACE_HIGH_ELF, { 0, 2, 0, 2, -2, 0 }, 13000, 210, 100, 15, LANGUAGE_HUMAN },
        { RACE_BEORNING, { 4, -4, -2, 0, 4, -2 }, 80000, 225, 30, 50, LANGUAGE_ANIMAL },
        { RACE_URUK_HAI, { 0, -4, -3, 0, 2, -3 }, 16000, 170, 30, 0, LANGUAGE_ORC },
        { RACE_HARAD, { 0, 0, -1, 0, 1, 0 }, 17000, 180, 30, 0, LANGUAGE_ORC },
        { RACE_ORC, { -1, -3, -3, -1, -1, -5 }, 9000, 120, 10, 0, LANGUAGE_ORC },
        { RACE_EASTERLING, { 0, 0, 0, 0, 0, 0 }, 17000, 180, 30, 0, LANGUAGE_COMMON },
        { RACE_URUK_LHUTH, { -1, -1, -3, 0, 1, -2 }, 16000, 170, 30, 0, LANGUAGE_ORC },
        { RACE_UNDEAD, { 0, 0, 0, 0, 0, 0 }, 5000, 180, 60, 0, LANGUAGE_COMMON },
        { RACE_OLOG_HAI, { 4, -4, -4, -3, 4, -3 }, 40000, 200, 30, 0, LANGUAGE_ORC },
        { RACE_HARADRIM, { 0, -2, -2, 2, 0, -3 }, 17000, 180, 30, 0, LANGUAGE_ORC },
        { RACE_TROLL, { 0, 0, 0, 0, 0, 0 }, 80000, 225, 30, 0, LANGUAGE_COMMON },
    } };

    // Returns race's traits, or null for a number no race uses.
    const RaceTraits* find_race_traits(int race)
    {
        const auto found = std::find_if(RACES.begin(), RACES.end(),
            [race](const RaceTraits& traits) -> bool { return traits.race == race; });
        if (found == RACES.end()) {
            return nullptr;
        }
        return &*found;
    }

} // namespace

AbilityModifiers ability_modifiers(int race)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return { };
    }
    return traits->modifiers;
}

int base_weight(int race, int sex)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return UNKNOWN_RACE_WEIGHT;
    }

    if (sex == SEX_FEMALE) {
        return traits->weight * FEMALE_WEIGHT_TENTHS / 10;
    }
    return traits->weight;
}

int base_height(int race, int sex)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return UNKNOWN_RACE_HEIGHT;
    }

    if (sex == SEX_FEMALE) {
        return traits->height * FEMALE_HEIGHT_TENTHS / 10;
    }
    return traits->height;
}

int base_perception(int race)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return 0;
    }
    return traits->perception;
}

int move_bonus(int race)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return 0;
    }
    return traits->move;
}

int spoken_language(int race)
{
    const RaceTraits* const traits = find_race_traits(race);
    if (traits == nullptr) {
        return LANGUAGE_COMMON;
    }
    return traits->language;
}

int player_body_type(int race)
{
    if (race == RACE_BEORNING) {
        return BODY_BEAR;
    }
    return BODY_HUMANOID;
}

} // namespace rots::class_catalog
