#include "rots/class_catalog/profession_coefficient.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

#include <limits>

namespace class_catalog = rots::class_catalog;
using class_catalog::profession_coefficient;
using class_catalog::square_root_coefficient;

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
