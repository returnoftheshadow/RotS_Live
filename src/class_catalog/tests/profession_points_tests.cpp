#include "rots/class_catalog/profession_points.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <optional>
#include <string>

namespace class_catalog = rots::class_catalog;
using class_catalog::ProfessionPoints;

namespace {

// The reason create() refuses split, or an empty string if it accepts it.
std::string create_refusal(const ProfessionPoints::Split& split)
{
    std::string error_message;
    if (ProfessionPoints::create(split, error_message)) {
        return "";
    }
    return error_message;
}

} // namespace

TEST(ClassCatalogProfessionPoints, AcceptsAnythingFromNothingToTheWholeBudget)
{
    EXPECT_EQ(create_refusal({ 0, 0, 0, 0, 0 }), "");
    EXPECT_EQ(create_refusal({ 0, 150, 0, 0, 0 }), "");
    EXPECT_EQ(create_refusal({ 0, 70, 20, 0, 60 }), "");
}

TEST(ClassCatalogProfessionPoints, RefusalsSayWhatIsWrongInTheFirstBadProfession)
{
    EXPECT_EQ(create_refusal({ 0, 0, 0, 0, -1 }), "Profession points cannot be negative.");
    EXPECT_EQ(create_refusal({ 0, 0, 0, 0, 151 }), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal({ 0, 100, 51, 0, 0 }), "Profession points total 151; the most is 150.");
    EXPECT_EQ(create_refusal({ 0, 151, -1, 0, 0 }), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal({ 0, -1, 151, 0, 0 }), "Profession points cannot be negative.");
}

TEST(ClassCatalogProfessionPoints, HugeValuesAreRefusedWithoutOverflow)
{
    constexpr int LARGEST = std::numeric_limits<int>::max();
    constexpr int SMALLEST = std::numeric_limits<int>::min();
    EXPECT_EQ(create_refusal({ 0, LARGEST, LARGEST, LARGEST, LARGEST }), "One profession has more than 150 points.");
    EXPECT_EQ(create_refusal({ 0, SMALLEST, 0, 0, 0 }), "Profession points cannot be negative.");
}

TEST(ClassCatalogProfessionPoints, ReportsEachProfessionTheTotalAndTheSplitWithoutSlotZero)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create({ 99, 10, 20, 30, 40 }, error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    EXPECT_EQ(points->points(class_catalog::PROFESSION_MAGE), 10);
    EXPECT_EQ(points->points(class_catalog::PROFESSION_MYSTIC), 20);
    EXPECT_EQ(points->points(class_catalog::PROFESSION_RANGER), 30);
    EXPECT_EQ(points->points(class_catalog::PROFESSION_WARRIOR), 40);
    EXPECT_EQ(points->total(), 100);
    EXPECT_EQ(points->split(), (ProfessionPoints::Split { 0, 10, 20, 30, 40 }));
}

TEST(ClassCatalogProfessionPoints, AProfessionOutsideTheFourHasNoPoints)
{
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create({ 0, 10, 20, 30, 40 }, error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    constexpr std::array<int, 3> INVALID_PROFESSIONS
        = { -1, class_catalog::PROFESSION_GENERAL, class_catalog::PROFESSION_WARRIOR + 1 };
    for (const int profession : INVALID_PROFESSIONS) {
        EXPECT_EQ(points->points(profession), 0) << profession;
    }
}
