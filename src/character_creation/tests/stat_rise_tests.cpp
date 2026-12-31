#include "rots/character_creation/stat_rise.h"

#include "rots/class_catalog/race_traits.h"
#include "scripted_random_source.h"

#include <gtest/gtest.h>

#include <array>
#include <optional>

namespace rots::character_creation {
namespace {

    // Coefficients of a character with points only in warrior.
    constexpr ProfessionCoefficients WARRIOR { 0, 0, 0, 0, 1000 };

    // Rolls with exactly these results, and fails the test on any other draw.
    RaisedAbility roll(int level, int ability_sum, int race,
        const ProfessionCoefficients& coefficients, std::optional<int> first_draw,
        std::optional<int> second_draw)
    {
        ScriptedRandomSource random;
        if (first_draw) {
            random.add_int(0, 99, *first_draw);
        }

        if (second_draw) {
            random.add_int(0, 99, *second_draw);
        }
        const RaisedAbility raised
            = roll_stat_rise(random, level, ability_sum, race, coefficients);
        EXPECT_EQ(random.unused_draws(), 0u);
        return raised;
    }

    TEST(StatRise, DrawsNothingUpToLevelSixOrPastTheHighestSum)
    {
        constexpr int HUMAN = class_catalog::RACE_HUMAN;
        EXPECT_EQ(roll(6, 80, HUMAN, WARRIOR, { }, { }), RaisedAbility::NONE);
        EXPECT_EQ(roll(7, 100, HUMAN, WARRIOR, { }, { }), RaisedAbility::NONE);
        // An Orc's modifiers add up to -14, so 86 counts as 100 and 85 as 99.
        EXPECT_EQ(roll(7, 86, class_catalog::RACE_ORC, WARRIOR, { }, { }), RaisedAbility::NONE);
        EXPECT_EQ(roll(7, 85, class_catalog::RACE_ORC, WARRIOR, 7, 0), RaisedAbility::STRENGTH);
    }

    TEST(StatRise, TheChanceFallsAsTheSumGrows)
    {
        // An ability sum and the highest first draw that still raises an ability.
        struct Case {
            int ability_sum; // The six abilities added up.
            int highest_success; // The highest first draw that succeeds.
        };
        constexpr std::array<Case, 11> CASES = { { { 99, 7 }, { 98, 8 }, { 97, 13 }, { 96, 17 },
            { 95, 22 }, { 94, 23 }, { 93, 28 }, { 92, 29 }, { 91, 34 }, { 87, 40 }, { 86, 44 } } };
        for (const Case& expected : CASES) {
            const int success = expected.highest_success;
            EXPECT_EQ(roll(10, expected.ability_sum, class_catalog::RACE_HUMAN, WARRIOR, success, 0),
                RaisedAbility::STRENGTH)
                << expected.ability_sum;
            EXPECT_EQ(
                roll(10, expected.ability_sum, class_catalog::RACE_HUMAN, WARRIOR, success + 1, { }),
                RaisedAbility::NONE)
                << expected.ability_sum;
        }
    }

    TEST(StatRise, TheStrongestProfessionFavoursItsAbility)
    {
        const auto pick = [](const ProfessionCoefficients& coefficients,
                              int second_draw) -> RaisedAbility {
            return roll(10, 80, class_catalog::RACE_HUMAN, coefficients, 0, second_draw);
        };
        EXPECT_EQ(pick(WARRIOR, 29), RaisedAbility::STRENGTH);
        EXPECT_EQ(pick(WARRIOR, 30), RaisedAbility::DEXTERITY);
        EXPECT_EQ(pick(WARRIOR, 44), RaisedAbility::WILL);
        EXPECT_EQ(pick(WARRIOR, 58), RaisedAbility::INTELLIGENCE);
        EXPECT_EQ(pick(WARRIOR, 72), RaisedAbility::CONSTITUTION);
        EXPECT_EQ(pick(WARRIOR, 99), RaisedAbility::LEARNING);

        // Three share 16 as 5 each, so 85 to 98 is learning and 99 raises nothing.
        constexpr ProfessionCoefficients THREE_TIED { 0, 700, 700, 700, 0 };
        EXPECT_EQ(pick(THREE_TIED, 13), RaisedAbility::STRENGTH);
        EXPECT_EQ(pick(THREE_TIED, 32), RaisedAbility::DEXTERITY);
        EXPECT_EQ(pick(THREE_TIED, 98), RaisedAbility::LEARNING);
        EXPECT_EQ(pick(THREE_TIED, 99), RaisedAbility::NONE);
    }

    // An Uruk-hai's mage coefficient can be below zero, and slot 0 never counts.
    TEST(StatRise, IgnoresTheGeneralSlot)
    {
        constexpr ProfessionCoefficients WEAK_MAGE { 1000, -100, 0, 0, 0 };
        EXPECT_EQ(
            roll(10, 80, class_catalog::RACE_HUMAN, WEAK_MAGE, 0, 18), RaisedAbility::STRENGTH);
        EXPECT_EQ(
            roll(10, 80, class_catalog::RACE_HUMAN, WEAK_MAGE, 0, 19), RaisedAbility::DEXTERITY);
    }

} // namespace
} // namespace rots::character_creation
