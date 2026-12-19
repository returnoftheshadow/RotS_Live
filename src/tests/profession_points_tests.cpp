#include "profession_points.h"

#include "db.h"
#include "owned_character.h"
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

TEST(ProfessionPoints, ApplyToSetsTheCharacterPointsAndFromCharacterReadsThemBack)
{
    owned_character character;
    std::string error_message;
    const std::optional<ProfessionPoints> split = ProfessionPoints::create(make_split(70, 20, 0, 60), error_message);
    ASSERT_TRUE(split.has_value()) << error_message;

    split->apply_to(*character);
    EXPECT_EQ(GET_PROF_POINTS(PROF_MAGE, character), 70);
    EXPECT_EQ(GET_PROF_POINTS(PROF_WARRIOR, character), 60);
    EXPECT_EQ(points_used(*character), CREATION_POINT_BUDGET);

    const std::optional<ProfessionPoints> read_back = ProfessionPoints::from_character(*character, error_message);
    ASSERT_TRUE(read_back.has_value()) << error_message;
    EXPECT_EQ(read_back->points(PROF_CLERIC), 20);
}

TEST(ProfessionPoints, MatchesComparesTheFourProfessionsOnly)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(make_split(70, 20, 0, 60), error_message);
    ASSERT_TRUE(points.has_value()) << error_message;

    char_prof_data profession_data {};
    profession_data.prof_coof[PROF_MAGE] = 70;
    profession_data.prof_coof[PROF_CLERIC] = 20;
    profession_data.prof_coof[PROF_WARRIOR] = 60;
    profession_data.prof_coof[PROF_GENERAL] = 5;
    EXPECT_TRUE(points->matches(profession_data));

    profession_data.prof_coof[PROF_RANGER] = 1;
    EXPECT_FALSE(points->matches(profession_data));
}

TEST(ProfessionPoints, MatchesIsFalseForASpreadOverTheBudget)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(make_split(70, 20, 0, 60), error_message);
    ASSERT_TRUE(points.has_value()) << error_message;

    char_prof_data profession_data {};
    profession_data.prof_coof[PROF_MAGE] = CREATION_POINT_STEP_CAP;
    EXPECT_FALSE(points->matches(profession_data));
}

TEST(ProfessionPoints, FromCharacterRefusesACharacterOverTheBudget)
{
    owned_character character;
    GET_PROF_POINTS(PROF_MAGE, character) = CREATION_POINT_STEP_CAP;
    std::string error_message;
    EXPECT_FALSE(ProfessionPoints::from_character(*character, error_message).has_value());
}
