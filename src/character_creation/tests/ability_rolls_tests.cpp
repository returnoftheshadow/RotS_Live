#include "rots/character_creation/ability_rolls.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/dice/seeded_random_source.h"
#include "scripted_random_source.h"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace rots::character_creation;
using namespace rots::class_catalog;

// Distinct rolls that sum to 83, so a test can tell which ability got which.
constexpr AbilityRolls DISTINCT_ROLLS = { 14, 18, 10, 16, 12, 13 };

// The sums a reroll accepts.
constexpr AbilitySumRange REROLL_SUMS { 80, 93 };

// A draw among equal professions: from 0 to highest, returning result.
struct TieDraw {
    int result; // How far past the current profession the chosen one stands.
    int highest; // One less than the number of equal professions.
};

// Points per profession: mage, mystic, ranger, warrior.
ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    return { 0, mage, mystic, ranger, warrior };
}

// Formats abilities into a compact string for test assertions.
std::string describe(const BaseAbilities& abilities)
{
    std::ostringstream text;
    text << "str " << abilities.strength << " int " << abilities.intelligence << " wil "
         << abilities.will << " dex " << abilities.dexterity << " con " << abilities.constitution
         << " lea " << abilities.learning;
    return text.str();
}

// The ability names from the lowest value to the highest, for a Human whose rolls are
// DISTINCT_ROLLS and whose equal professions draw tie_draws.
std::string ability_order(
    const ProfessionPoints::Split& points, const std::vector<TieDraw>& tie_draws)
{
    ScriptedRandomSource random;
    for (const TieDraw& tie_draw : tie_draws) {
        random.add_int(0, tie_draw.highest, tie_draw.result);
    }
    random.add_ability_dice(DISTINCT_ROLLS);
    const BaseAbilities rolled
        = roll_base_abilities(random, points, RACE_HUMAN, CREATION_ABILITY_SUMS);
    EXPECT_EQ(0u, random.unused_draws());

    std::vector<std::pair<int, std::string>> named_values
        = { { rolled.strength, "str" }, { rolled.intelligence, "int" }, { rolled.will, "wil" },
              { rolled.dexterity, "dex" }, { rolled.constitution, "con" },
              { rolled.learning, "lea" } };
    std::sort(named_values.begin(), named_values.end());
    std::string names;
    for (const auto& [value, name] : named_values) {
        if (!names.empty()) {
            names += " ";
        }
        names += name;
    }
    return names;
}

// The abilities a class without equal professions gets from sets of rolls, the last accepted.
std::string roll_until_accepted(int race, const ProfessionPoints::Split& points,
    AbilitySumRange sums, const std::vector<AbilityRolls>& sets)
{
    ScriptedRandomSource random;
    for (const AbilityRolls& rolls : sets) {
        random.add_ability_dice(rolls);
    }
    const BaseAbilities rolled = roll_base_abilities(random, points, race, sums);
    EXPECT_EQ(0u, random.unused_draws());
    return describe(rolled);
}

} // namespace

TEST(AbilityRolls, FollowTheProfessionsFromFewestPointsToMost)
{
    const ProfessionPoints::Split mage_primary = make_split(100, 25, 16, 9);
    EXPECT_EQ("str con dex lea wil int", ability_order(mage_primary, { }));
    const ProfessionPoints::Split mystic_primary = make_split(25, 100, 9, 16);
    EXPECT_EQ("dex con str lea int wil", ability_order(mystic_primary, { }));
    const ProfessionPoints::Split warrior_primary = make_split(9, 16, 25, 100);
    EXPECT_EQ("int lea wil con dex str", ability_order(warrior_primary, { }));
}

TEST(AbilityRolls, EqualProfessionsStandInTheOrderMageMysticRangerWarriorBeforeTheDraws)
{
    const ProfessionPoints::Split three_equal = make_split(36, 36, 36, 42);
    EXPECT_EQ("int lea wil con dex str", ability_order(three_equal, { { 0, 2 }, { 0, 1 } }));
    EXPECT_EQ("int lea dex con wil str", ability_order(three_equal, { { 0, 2 }, { 1, 1 } }));
    EXPECT_EQ("wil lea int con dex str", ability_order(three_equal, { { 1, 2 }, { 0, 1 } }));
    EXPECT_EQ("wil lea dex con int str", ability_order(three_equal, { { 1, 2 }, { 1, 1 } }));
    EXPECT_EQ("dex lea wil con int str", ability_order(three_equal, { { 2, 2 }, { 0, 1 } }));
    EXPECT_EQ("dex lea int con wil str", ability_order(three_equal, { { 2, 2 }, { 1, 1 } }));

    const ProfessionPoints::Split all_equal = make_split(37, 37, 37, 37);
    EXPECT_EQ("int con wil lea dex str",
        ability_order(all_equal, { { 0, 3 }, { 0, 2 }, { 0, 1 } }));
    EXPECT_EQ("str con int lea wil dex",
        ability_order(all_equal, { { 3, 3 }, { 2, 2 }, { 1, 1 } }));

    const ProfessionPoints::Split two_pairs = make_split(25, 9, 9, 25);
    EXPECT_EQ("wil con dex lea int str", ability_order(two_pairs, { { 0, 1 }, { 0, 1 } }));
    EXPECT_EQ("dex con wil lea str int", ability_order(two_pairs, { { 1, 1 }, { 1, 1 } }));
}

TEST(AbilityRolls, TiesCompareTheRacesScaledPoints)
{
    // An Uruk-Hai's 16 mage points count as much as 9 points of any other profession.
    const ProfessionPoints::Split points = make_split(16, 100, 25, 9);
    ScriptedRandomSource random;
    random.add_int(0, 1, 1);
    random.add_ability_dice(DISTINCT_ROLLS);
    const BaseAbilities rolled
        = roll_base_abilities(random, points, RACE_URUK_HAI, CREATION_ABILITY_SUMS);
    EXPECT_EQ(0u, random.unused_draws());
    EXPECT_EQ("str 11 int 10 wil 16 dex 17 con 15 lea 12", describe(rolled));
}

TEST(AbilityRolls, ConstitutionBeatsLearningFromAHitPointCoefficientOf3000)
{
    const ProfessionPoints::Split below_threshold = make_split(5, 0, 1, 74);
    EXPECT_EQ("wil con dex lea int str", ability_order(below_threshold, { }));
    const ProfessionPoints::Split at_threshold = make_split(5, 0, 3, 73);
    EXPECT_EQ("wil lea dex con int str", ability_order(at_threshold, { }));
}

TEST(AbilityRolls, RepeatWholeSetsUntilTheSumIsInRange)
{
    constexpr AbilityRolls SUM_OF_79 = { 18, 18, 18, 10, 8, 7 };
    constexpr AbilityRolls SUM_OF_80 = { 18, 18, 18, 10, 9, 7 };
    constexpr AbilityRolls SUM_OF_85 = { 8, 11, 12, 18, 18, 18 };
    constexpr AbilityRolls SUM_OF_86 = { 9, 11, 12, 18, 18, 18 };
    constexpr AbilityRolls SUM_OF_93 = { 18, 18, 18, 18, 12, 9 };
    constexpr AbilityRolls SUM_OF_94 = { 18, 18, 18, 18, 12, 10 };
    const ProfessionPoints::Split points = make_split(100, 25, 16, 9);
    EXPECT_EQ("str 8 int 19 wil 19 dex 11 con 10 lea 19",
        roll_until_accepted(
            RACE_HUMAN, points, CREATION_ABILITY_SUMS, { SUM_OF_79, SUM_OF_86, SUM_OF_80 }));
    EXPECT_EQ("str 9 int 19 wil 19 dex 13 con 12 lea 19",
        roll_until_accepted(RACE_HUMAN, points, CREATION_ABILITY_SUMS, { SUM_OF_86, SUM_OF_85 }));
    EXPECT_EQ("str 10 int 19 wil 19 dex 19 con 13 lea 19",
        roll_until_accepted(RACE_HUMAN, points, REROLL_SUMS, { SUM_OF_94, SUM_OF_93 }));
}

TEST(AbilityRolls, AcceptTheLowestAndHighestPossibleSums)
{
    const ProfessionPoints::Split points = make_split(100, 25, 16, 9);
    EXPECT_EQ("str 4 int 4 wil 4 dex 4 con 4 lea 4",
        roll_until_accepted(RACE_HUMAN, points, { MIN_ABILITY_SUM, MIN_ABILITY_SUM },
            { { 3, 3, 3, 3, 3, 3 } }));
    EXPECT_EQ("str 19 int 19 wil 19 dex 19 con 19 lea 19",
        roll_until_accepted(RACE_HUMAN, points, { MAX_ABILITY_SUM, MAX_ABILITY_SUM },
            { { 18, 18, 18, 18, 18, 18 } }));
}

#ifndef NDEBUG
TEST(AbilityRolls, ARangeNoRollsCanReachIsCaughtInsteadOfRollingForever)
{
    const std::vector<AbilitySumRange> impossible_ranges { { 0, MIN_ABILITY_SUM - 1 },
        { MAX_ABILITY_SUM + 1, 200 }, { 85, 80 } };
    const ProfessionPoints::Split points = make_split(37, 37, 37, 37);
    for (const AbilitySumRange& sums : impossible_ranges) {
        rots::dice::SeededRandomSource random(7);
        EXPECT_DEATH_IF_SUPPORTED(
            static_cast<void>(roll_base_abilities(random, points, RACE_HUMAN, sums)),
            "MAX_ABILITY_SUM")
            << sums.lowest << " to " << sums.highest;
    }
}
#endif

TEST(AbilityRolls, TheRaceChangesEachAbilityButNeverBelowOne)
{
    constexpr AbilityRolls LOWEST_ROLL_OF_THREE = { 18, 18, 18, 18, 5, 3 };
    const ProfessionPoints::Split warrior = make_split(9, 16, 25, 100);
    EXPECT_EQ("str 23 int 1 wil 15 dex 16 con 23 lea 3",
        roll_until_accepted(RACE_OLOG_HAI, warrior, REROLL_SUMS, { LOWEST_ROLL_OF_THREE }));
}

TEST(AbilityRolls, OneSeedGivesOneCharacter)
{
    rots::dice::SeededRandomSource first(7);
    rots::dice::SeededRandomSource second(7);
    const ProfessionPoints::Split points = make_split(37, 37, 37, 37);
    const BaseAbilities rolled
        = roll_base_abilities(first, points, RACE_HUMAN, CREATION_ABILITY_SUMS);
    const BaseAbilities second_rolled
        = roll_base_abilities(second, points, RACE_HUMAN, CREATION_ABILITY_SUMS);
    const std::string first_text = describe(rolled);
    const std::string second_text = describe(second_rolled);
    EXPECT_EQ(first_text, second_text);
    // A Human's abilities are the six rolls, each one higher.
    const int sum = rolled.strength + rolled.intelligence + rolled.will + rolled.dexterity
        + rolled.constitution + rolled.learning - 6;
    EXPECT_GE(sum, CREATION_ABILITY_SUMS.lowest);
    EXPECT_LE(sum, CREATION_ABILITY_SUMS.highest);
}

TEST(ScriptedRandomSource, ADrawTheScriptLacksFailsTheTestAndLetsTheRollsEnd)
{
    ScriptedRandomSource random;
    random.add_int(1, 6, 6);
    const ProfessionPoints::Split points = make_split(100, 25, 16, 9);
    testing::TestPartResultArray failures;
    BaseAbilities rolled;
    {
        const testing::ScopedFakeTestPartResultReporter reporter(
            testing::ScopedFakeTestPartResultReporter::INTERCEPT_ONLY_CURRENT_THREAD, &failures);
        rolled = roll_base_abilities(random, points, RACE_HUMAN, CREATION_ABILITY_SUMS);
    }
    EXPECT_EQ("str 15 int 15 wil 15 dex 15 con 15 lea 15", describe(rolled));
    ASSERT_GT(failures.size(), 0);
    const testing::TestPartResult& result = failures.GetTestPartResult(0);
    const std::string first_failure = result.message();
    const std::size_t found_pos = first_failure.find("More draws than the script has.");
    EXPECT_NE(std::string::npos, found_pos);
}

TEST(ScriptedRandomSource, RollsThatTheSubstituteDiceCannotEndStopTheProgram)
{
    ScriptedRandomSource random;
    const ProfessionPoints::Split points = make_split(100, 25, 16, 9);
    EXPECT_DEATH_IF_SUPPORTED(
        static_cast<void>(
            roll_base_abilities(random, points, RACE_HUMAN, { MIN_ABILITY_SUM, MIN_ABILITY_SUM })),
        "The rolls did not end");
}
