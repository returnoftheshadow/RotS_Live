#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace class_catalog = rots::class_catalog;
using class_catalog::AbilityModifiers;

TEST(ClassCatalogRaceTraits, ModifiersNameTheAbilityTheyChange)
{
    const AbilityModifiers dwarf = class_catalog::ability_modifiers(class_catalog::RACE_DWARF);
    EXPECT_EQ(dwarf.strength, 2);
    EXPECT_EQ(dwarf.intelligence, 0);
    EXPECT_EQ(dwarf.will, -2);
    EXPECT_EQ(dwarf.dexterity, -3);
    EXPECT_EQ(dwarf.constitution, 4);
    EXPECT_EQ(dwarf.learning, -1);
    EXPECT_EQ(dwarf.total(), 0);
    const AbilityModifiers orc = class_catalog::ability_modifiers(class_catalog::RACE_ORC);
    EXPECT_EQ(orc.total(), -14);
}

TEST(ClassCatalogRaceTraits, OnlyFemalesAreLighterAndShorter)
{
    constexpr std::array<int, 4> NON_FEMALE_SEXES
        = { class_catalog::SEX_NEUTRAL, class_catalog::SEX_MALE, 3, -1 };
    for (const int sex : NON_FEMALE_SEXES) {
        EXPECT_EQ(class_catalog::base_weight(class_catalog::RACE_HUMAN, sex), 17000) << sex;
        EXPECT_EQ(class_catalog::base_height(class_catalog::RACE_HUMAN, sex), 180) << sex;
    }
    EXPECT_EQ(class_catalog::base_weight(class_catalog::RACE_HUMAN, class_catalog::SEX_FEMALE), 13600);
    EXPECT_EQ(class_catalog::base_height(class_catalog::RACE_HUMAN, class_catalog::SEX_FEMALE), 162);
    // 202.5, rounded down.
    EXPECT_EQ(class_catalog::base_height(class_catalog::RACE_BEORNING, class_catalog::SEX_FEMALE), 202);
}

TEST(ClassCatalogRaceTraits, EachRaceHasItsPerception)
{
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_DWARF), 0);
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_ORC), 10);
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_HUMAN), 30);
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_WOOD_ELF), 50);
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_UNDEAD), 60);
    EXPECT_EQ(class_catalog::base_perception(class_catalog::RACE_HIGH_ELF), 100);
}

TEST(ClassCatalogRaceTraits, OnlyElvesAndBeorningsHaveExtraMovement)
{
    EXPECT_EQ(class_catalog::move_bonus(class_catalog::RACE_WOOD_ELF), 15);
    EXPECT_EQ(class_catalog::move_bonus(class_catalog::RACE_HIGH_ELF), 15);
    EXPECT_EQ(class_catalog::move_bonus(class_catalog::RACE_BEORNING), 50);
    for (int race = -1; race <= 21; ++race) {
        const bool has_bonus = race == class_catalog::RACE_WOOD_ELF || race == class_catalog::RACE_HIGH_ELF
            || race == class_catalog::RACE_BEORNING;
        EXPECT_EQ(class_catalog::move_bonus(race) != 0, has_bonus) << race;
    }
}

TEST(ClassCatalogRaceTraits, EachRaceSpeaksItsLanguage)
{
    EXPECT_EQ(class_catalog::spoken_language(class_catalog::RACE_EASTERLING), 0);
    EXPECT_EQ(class_catalog::spoken_language(class_catalog::RACE_BEORNING), 121);
    EXPECT_EQ(class_catalog::spoken_language(class_catalog::RACE_HOBBIT), 122);
    EXPECT_EQ(class_catalog::spoken_language(class_catalog::RACE_HARADRIM), 123);
}

TEST(ClassCatalogRaceTraits, OnlyBeorningsHaveABearsBody)
{
    EXPECT_EQ(class_catalog::player_body_type(class_catalog::RACE_BEORNING), 15);
    EXPECT_EQ(class_catalog::player_body_type(class_catalog::RACE_HUMAN), 1);
    EXPECT_EQ(class_catalog::player_body_type(class_catalog::RACE_OLOG_HAI), 1);
    EXPECT_EQ(class_catalog::player_body_type(-1), 1);
}

TEST(ClassCatalogRaceTraits, ANumberNoRaceUsesHasNoModifiersAndOneSizeForEverySex)
{
    constexpr std::array<int, 8> UNKNOWN_RACES = { -1, 7, 10, 19, 21, 32,
        std::numeric_limits<int>::min(), std::numeric_limits<int>::max() };
    constexpr std::array<int, 2> SEXES = { class_catalog::SEX_MALE, class_catalog::SEX_FEMALE };
    for (const int race : UNKNOWN_RACES) {
        const AbilityModifiers modifiers = class_catalog::ability_modifiers(race);
        EXPECT_EQ(modifiers.strength, 0) << race;
        EXPECT_EQ(modifiers.intelligence, 0) << race;
        EXPECT_EQ(modifiers.will, 0) << race;
        EXPECT_EQ(modifiers.dexterity, 0) << race;
        EXPECT_EQ(modifiers.constitution, 0) << race;
        EXPECT_EQ(modifiers.learning, 0) << race;
        EXPECT_EQ(class_catalog::base_perception(race), 0) << race;
        EXPECT_EQ(class_catalog::spoken_language(race), 0) << race;
        for (const int sex : SEXES) {
            EXPECT_EQ(class_catalog::base_weight(race, sex), 15000) << race;
            EXPECT_EQ(class_catalog::base_height(race, sex), 200) << race;
        }
    }
}
