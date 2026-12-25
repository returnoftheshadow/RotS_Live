#include "rots/class_catalog/profession_coefficient.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>

namespace class_catalog = rots::class_catalog;
using class_catalog::doubled_square_root_coefficient;
using class_catalog::hit_point_coefficient;
using class_catalog::profession_coefficient;
using class_catalog::square_root_coefficient;

namespace {

// Returns a profession split ordered as mage, mystic, ranger, warrior.
class_catalog::ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    return { 0, mage, mystic, ranger, warrior };
}

// Returns hit_point_coefficient for the given profession split and race.
int hit_points_for(int mage, int mystic, int ranger, int warrior, int race)
{
    const class_catalog::ProfessionPoints::Split split = make_split(mage, mystic, ranger, warrior);
    return hit_point_coefficient(split, race);
}

} // namespace

TEST(ClassCatalogProfessionCoefficient, IsOneHundredTimesTheSquareRootRoundedDown)
{
    EXPECT_EQ(square_root_coefficient(0), 0);
    EXPECT_EQ(square_root_coefficient(170), 1303);
    for (int points = 0; points <= class_catalog::MAX_COEFFICIENT_POINTS; ++points) {
        const int coefficient = square_root_coefficient(points);
        EXPECT_LE(coefficient * coefficient, points * 10000) << points;
        EXPECT_GT((coefficient + 1) * (coefficient + 1), points * 10000) << points;
    }
}

TEST(ClassCatalogProfessionCoefficient, PointsOutsideTheTableCountAsItsNearestEnd)
{
    EXPECT_EQ(square_root_coefficient(-1), 0);
    EXPECT_EQ(square_root_coefficient(std::numeric_limits<int>::min()), 0);
    EXPECT_EQ(square_root_coefficient(171), 1303);
    EXPECT_EQ(square_root_coefficient(std::numeric_limits<int>::max()), 1303);
}

TEST(ClassCatalogDoubledSquareRoot, IsTwoHundredTimesTheSquareRootRoundedDown)
{
    const auto expect_rounded_down = [](std::int64_t value) -> void {
        const std::int64_t coefficient = doubled_square_root_coefficient(static_cast<int>(value));
        EXPECT_LE(coefficient * coefficient, value * 40000) << value;
        EXPECT_GT((coefficient + 1) * (coefficient + 1), value * 40000) << value;
    };
    // Weapon speed and damage never pass more than 10000.
    for (std::int64_t value = 0; value <= 10000; ++value) {
        expect_rounded_down(value);
    }

    // Rounding is hardest to get right beside a perfect square.
    constexpr std::int64_t LARGEST_ROOT = 46340;
    for (std::int64_t root = 101; root <= LARGEST_ROOT; ++root) {
        expect_rounded_down(root * root - 1);
        expect_rounded_down(root * root);
        expect_rounded_down(root * root + 1);
    }
    expect_rounded_down(std::numeric_limits<int>::max());
}

TEST(ClassCatalogDoubledSquareRoot, IsExactWhereInterpolatingTheCoefficientTableIsNot)
{
    // Interpolating square_root_coefficient at a quarter of the value gives 3479, 5206 and 5212.
    EXPECT_EQ(doubled_square_root_coefficient(303), 3481);
    EXPECT_EQ(doubled_square_root_coefficient(678), 5207);
    EXPECT_EQ(doubled_square_root_coefficient(714), 5344);
}

TEST(ClassCatalogProfessionCoefficient, AnOrcGetsTwoThirdsRoundedUpInEveryProfession)
{
    for (int profession = class_catalog::PROFESSION_MAGE; profession <= class_catalog::PROFESSION_WARRIOR;
        ++profession) {
        EXPECT_EQ(profession_coefficient(0, profession, class_catalog::RACE_ORC), 0) << profession;
        EXPECT_EQ(profession_coefficient(1, profession, class_catalog::RACE_ORC), 67) << profession;
        EXPECT_EQ(profession_coefficient(9, profession, class_catalog::RACE_ORC), 200) << profession;
        EXPECT_EQ(profession_coefficient(100, profession, class_catalog::RACE_ORC), 667) << profession;
    }
}

TEST(ClassCatalogProfessionCoefficient, AnUrukHaiLosesOneHundredAsAMageOnly)
{
    EXPECT_EQ(profession_coefficient(100, class_catalog::PROFESSION_MAGE, class_catalog::RACE_URUK_HAI), 900);
    EXPECT_EQ(profession_coefficient(0, class_catalog::PROFESSION_MAGE, class_catalog::RACE_URUK_HAI), -100);
    EXPECT_EQ(profession_coefficient(100, class_catalog::PROFESSION_MYSTIC, class_catalog::RACE_URUK_HAI), 1000);
    EXPECT_EQ(profession_coefficient(100, class_catalog::PROFESSION_WARRIOR, class_catalog::RACE_URUK_HAI), 1000);
}

TEST(ClassCatalogProfessionCoefficient, OtherRacesGetTheWholeCoefficient)
{
    constexpr std::array<int, 3> UNSCALED_RACES
        = { class_catalog::RACE_HUMAN, class_catalog::RACE_URUK_LHUTH, class_catalog::RACE_OLOG_HAI };
    for (const int race : UNSCALED_RACES) {
        EXPECT_EQ(profession_coefficient(100, class_catalog::PROFESSION_MAGE, race), 1000) << race;
    }
}

TEST(ClassCatalogHitPointCoefficient, WidensEachWeightBeforeMultiplicationAndAddition)
{
    // Each split weighs 3,600,000,000 points, whose square root is exactly 60,000.
    const class_catalog::ProfessionPoints::Split warrior_only = make_split(0, 0, 0, 1200000000);
    const class_catalog::ProfessionPoints::Split ranger_only = make_split(0, 0, 1800000000, 0);
    const class_catalog::ProfessionPoints::Split combined = make_split(0, 0, 900000000, 600000000);
    const std::array<class_catalog::ProfessionPoints::Split, 3> splits
        = { warrior_only, ranger_only, combined };
    for (const class_catalog::ProfessionPoints::Split& split : splits) {
        EXPECT_EQ(hit_point_coefficient(split, class_catalog::RACE_HUMAN), 12000000);
    }
}

TEST(ClassCatalogHitPointCoefficient, CountsWarriorThreeTimesRangerTwiceAndMysticOnce)
{
    EXPECT_EQ(0, hit_points_for(150, 0, 0, 0, class_catalog::RACE_HUMAN));
    EXPECT_EQ(2000, hit_points_for(0, 100, 0, 0, class_catalog::RACE_HUMAN));
    EXPECT_EQ(2828, hit_points_for(0, 0, 100, 0, class_catalog::RACE_HUMAN));
    EXPECT_EQ(3464, hit_points_for(0, 0, 0, 100, class_catalog::RACE_HUMAN));
    EXPECT_EQ(2993, hit_points_for(5, 0, 1, 74, class_catalog::RACE_HUMAN));
    EXPECT_EQ(3000, hit_points_for(5, 0, 3, 73, class_catalog::RACE_HUMAN));
}

TEST(ClassCatalogHitPointCoefficient, AnOrcsPointsCountFourSevenths)
{
    EXPECT_EQ(2618, hit_points_for(0, 0, 0, 100, class_catalog::RACE_ORC));
    // 252 weighted points make exactly 144.
    EXPECT_EQ(2400, hit_points_for(0, 0, 0, 84, class_catalog::RACE_ORC));
}
