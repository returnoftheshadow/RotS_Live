#include "rots/class_catalog/profession_coefficient.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <limits>

namespace class_catalog = rots::class_catalog;
using class_catalog::hit_point_coefficient;
using class_catalog::profession_coefficient;
using class_catalog::square_root_coefficient;

namespace {

// Points per profession: mage, mystic, ranger, warrior.
class_catalog::ProfessionPoints::Split make_split(int mage, int mystic, int ranger, int warrior)
{
    return { 0, mage, mystic, ranger, warrior };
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
    for (const int race : { class_catalog::RACE_HUMAN, class_catalog::RACE_URUK_LHUTH, class_catalog::RACE_OLOG_HAI }) {
        EXPECT_EQ(profession_coefficient(100, class_catalog::PROFESSION_MAGE, race), 1000) << race;
    }
}

TEST(ClassCatalogHitPointCoefficient, WidensEachWeightBeforeMultiplicationAndAddition)
{
    // Each split weighs 3,600,000,000 points, whose square root is exactly 60,000.
    for (const auto& split : { make_split(0, 0, 0, 1200000000), make_split(0, 0, 1800000000, 0),
             make_split(0, 0, 900000000, 600000000) }) {
        EXPECT_EQ(hit_point_coefficient(split, class_catalog::RACE_HUMAN), 12000000);
    }
}

TEST(ClassCatalogHitPointCoefficient, CountsWarriorThreeTimesRangerTwiceAndMysticOnce)
{
    EXPECT_EQ(0, hit_point_coefficient(make_split(150, 0, 0, 0), class_catalog::RACE_HUMAN));
    EXPECT_EQ(2000, hit_point_coefficient(make_split(0, 100, 0, 0), class_catalog::RACE_HUMAN));
    EXPECT_EQ(2828, hit_point_coefficient(make_split(0, 0, 100, 0), class_catalog::RACE_HUMAN));
    EXPECT_EQ(3464, hit_point_coefficient(make_split(0, 0, 0, 100), class_catalog::RACE_HUMAN));
    EXPECT_EQ(2993, hit_point_coefficient(make_split(5, 0, 1, 74), class_catalog::RACE_HUMAN));
    EXPECT_EQ(3000, hit_point_coefficient(make_split(5, 0, 3, 73), class_catalog::RACE_HUMAN));
}

TEST(ClassCatalogHitPointCoefficient, AnOrcsPointsCountFourSevenths)
{
    EXPECT_EQ(2618, hit_point_coefficient(make_split(0, 0, 0, 100), class_catalog::RACE_ORC));
    // 252 weighted points make exactly 144.
    EXPECT_EQ(2400, hit_point_coefficient(make_split(0, 0, 0, 84), class_catalog::RACE_ORC));
}
