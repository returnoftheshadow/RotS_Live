#include "profession_points.h"

#include "db.h"
#include "owned_character.h"
#include "standard_classes.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace {

ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    ProfessionPoints::Split split {};
    split[PROF_MAGE] = mage;
    split[PROF_CLERIC] = mystic;
    split[PROF_RANGER] = ranger;
    split[PROF_WARRIOR] = warrior;
    return split;
}

} // namespace

TEST(ProfessionPoints, CreateAcceptsTheWholeBudget)
{
    std::string error_message;
    const std::optional<ProfessionPoints> split = ProfessionPoints::create(make_split(70, 20, 0, 60), error_message);
    ASSERT_TRUE(split.has_value()) << error_message;
    EXPECT_EQ(split->total(), CREATION_POINT_BUDGET);
}

TEST(ProfessionPoints, CreateAcceptsLessThanTheBudget)
{
    std::string error_message;
    EXPECT_TRUE(ProfessionPoints::create(make_split(10, 0, 0, 0), error_message).has_value()) << error_message;
}

TEST(ProfessionPoints, CreateRefusesOnePointOverTheBudget)
{
    std::string error_message;
    EXPECT_FALSE(ProfessionPoints::create(make_split(CREATION_POINT_BUDGET, 1, 0, 0), error_message).has_value());
    EXPECT_NE(error_message.find(std::to_string(CREATION_POINT_BUDGET)), std::string::npos);
}

TEST(ProfessionPoints, CreateRefusesOneProfessionOverTheBudget)
{
    std::string error_message;
    EXPECT_FALSE(ProfessionPoints::create(make_split(CREATION_POINT_BUDGET + 1, 0, 0, 0), error_message).has_value());
    EXPECT_EQ(error_message, "One profession has more than " + std::to_string(CREATION_POINT_BUDGET) + " points.");
}

TEST(ProfessionPoints, CreateRefusesANegativeProfession)
{
    std::string error_message;
    EXPECT_FALSE(ProfessionPoints::create(make_split(-1, 0, 0, 0), error_message).has_value());
    EXPECT_FALSE(error_message.empty());
}

TEST(ProfessionPoints, CreateIgnoresTheUnusedSlot)
{
    ProfessionPoints::Split split = make_split(10, 0, 0, 0);
    split[PROF_GENERAL] = 99;
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(split, error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    EXPECT_EQ(points->total(), 10);
}

TEST(ProfessionPoints, PointsOutsideTheFourProfessionsAreZero)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(make_split(100, 25, 16, 9), error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    EXPECT_EQ(points->points(PROF_GENERAL), 0);
    EXPECT_EQ(points->points(PROF_WARRIOR + 1), 0);
}

TEST(ProfessionPoints, SettingPointsChangesTheCharacterAndAllottedPointsReadsThemBack)
{
    owned_character character;
    std::string error_message;
    const std::optional<ProfessionPoints> split = ProfessionPoints::create(make_split(70, 20, 0, 60), error_message);
    ASSERT_TRUE(split.has_value()) << error_message;

    set_profession_points(*character, *split);
    EXPECT_EQ(GET_PROF_POINTS(PROF_MAGE, character), 70);
    EXPECT_EQ(GET_PROF_POINTS(PROF_WARRIOR, character), 60);
    EXPECT_EQ(points_used(*character), CREATION_POINT_BUDGET);

    const std::optional<ProfessionPoints> read_back = allotted_points(*character, error_message);
    ASSERT_TRUE(read_back.has_value()) << error_message;
    EXPECT_EQ(read_back->points(PROF_CLERIC), 20);
}

TEST(ProfessionPoints, MatchingAStandardClassComparesTheFourProfessionsOnly)
{
    const StandardClass* const healer = find_standard_class('h');
    ASSERT_NE(healer, nullptr);

    owned_character character;
    GET_PROF_POINTS(PROF_MAGE, character) = 25;
    GET_PROF_POINTS(PROF_CLERIC, character) = 121;
    GET_PROF_POINTS(PROF_WARRIOR, character) = 4;
    GET_PROF_POINTS(PROF_GENERAL, character) = 5;
    EXPECT_EQ(find_standard_class_matching(*character), healer);

    GET_PROF_POINTS(PROF_RANGER, character) = 1;
    EXPECT_EQ(find_standard_class_matching(*character), nullptr);
}

TEST(ProfessionPoints, AStandardClassWithOnePointMovedOrRemovedIsCustom)
{
    const StandardClassList& classes = standard_classes();
    for (const StandardClass& standard_class : classes) {
        owned_character character;
        for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
            GET_PROF_POINTS(profession, character) = standard_class.points.points(profession);
        }
        EXPECT_EQ(find_standard_class_matching(*character), &standard_class) << standard_class.name;

        for (int giver = PROF_MAGE; giver <= PROF_WARRIOR; ++giver) {
            if (GET_PROF_POINTS(giver, character) == 0) {
                continue;
            }
            GET_PROF_POINTS(giver, character) -= 1;
            EXPECT_EQ(find_standard_class_matching(*character), nullptr)
                << standard_class.name << " without a point of profession " << giver;
            for (int taker = PROF_MAGE; taker <= PROF_WARRIOR; ++taker) {
                if (taker == giver) {
                    continue;
                }
                GET_PROF_POINTS(taker, character) += 1;
                EXPECT_EQ(find_standard_class_matching(*character), nullptr)
                    << standard_class.name << " with a point moved from profession " << giver
                    << " to " << taker;
                GET_PROF_POINTS(taker, character) -= 1;
            }
            GET_PROF_POINTS(giver, character) += 1;
        }
    }
}

TEST(ProfessionPoints, ASpreadOverTheBudgetMatchesNoStandardClass)
{
    owned_character character;
    GET_PROF_POINTS(PROF_MAGE, character) = CREATION_POINT_STEP_CAP;
    EXPECT_EQ(find_standard_class_matching(*character), nullptr);
}

TEST(ProfessionPoints, AllottedPointsRefusesACharacterOverTheBudget)
{
    owned_character character;
    GET_PROF_POINTS(PROF_MAGE, character) = CREATION_POINT_STEP_CAP;
    std::string error_message;
    EXPECT_FALSE(allotted_points(*character, error_message).has_value());
}
