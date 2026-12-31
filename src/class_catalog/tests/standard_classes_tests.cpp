#include "rots/class_catalog/standard_classes.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace class_catalog = rots::class_catalog;
using class_catalog::ProfessionPoints;
using class_catalog::StandardClass;

namespace {

// Expected menu entry for a preset standard class.
struct ExpectedClass {
    char letter; // Lower-case menu key expected for this class.
    std::string_view name; // Canonical display name expected for this class.
    ProfessionPoints::Split points; // Expected profession point split, with slot 0 zero.
};

// Every standard class in menu order.
constexpr std::array<ExpectedClass, 10> EXPECTED_CLASSES = { {
    { 't', "Mystic", { 0, 25, 100, 9, 16 } },
    { 'r', "Ranger", { 0, 16, 9, 100, 25 } },
    { 'w', "Warrior", { 0, 9, 16, 25, 100 } },
    { 'm', "Mage", { 0, 100, 25, 16, 9 } },
    { 'n', "Conjurer", { 0, 64, 64, 9, 13 } },
    { 'i', "Wizard", { 0, 121, 16, 9, 4 } },
    { 'h', "Healer", { 0, 25, 121, 0, 4 } },
    { 's', "Swashbuckler", { 0, 9, 13, 64, 64 } },
    { 'b', "Barbarian", { 0, 0, 4, 25, 121 } },
    { 'a', "Adventurer", { 0, 36, 36, 36, 42 } },
} };

} // namespace

TEST(ClassCatalogStandardClasses, ListsEveryClassInMenuOrder)
{
    const class_catalog::StandardClassList& classes = class_catalog::standard_classes();
    ASSERT_EQ(classes.size(), EXPECTED_CLASSES.size());
    for (std::size_t class_index = 0; class_index < EXPECTED_CLASSES.size(); ++class_index) {
        const ExpectedClass& expected = EXPECTED_CLASSES[class_index];
        EXPECT_EQ(classes[class_index].letter, expected.letter) << expected.name;
        EXPECT_EQ(classes[class_index].name, expected.name);
        EXPECT_EQ(classes[class_index].points.split(), expected.points) << expected.name;
    }
}

TEST(ClassCatalogStandardClasses, FindsEachClassByLetterNameAndPoints)
{
    const class_catalog::StandardClassList& classes = class_catalog::standard_classes();
    for (const StandardClass& standard_class : classes) {
        EXPECT_EQ(class_catalog::find_standard_class(standard_class.letter), &standard_class) << standard_class.name;
        EXPECT_EQ(class_catalog::find_standard_class_named(standard_class.name), &standard_class)
            << standard_class.name;
        EXPECT_EQ(class_catalog::find_standard_class_with_points(standard_class.points), &standard_class)
            << standard_class.name;
    }
    const StandardClass* const by_name = class_catalog::find_standard_class_named("bArBaRiAn");
    const StandardClass* const by_letter = class_catalog::find_standard_class('b');
    EXPECT_EQ(by_name, by_letter);
}

TEST(ClassCatalogStandardClasses, FindsNothingForAnythingElse)
{
    EXPECT_EQ(class_catalog::find_standard_class('M'), nullptr);
    EXPECT_EQ(class_catalog::find_standard_class('o'), nullptr);
    EXPECT_EQ(class_catalog::find_standard_class('\0'), nullptr);
    EXPECT_EQ(class_catalog::find_standard_class_named(""), nullptr);
    EXPECT_EQ(class_catalog::find_standard_class_named("Barbarians"), nullptr);

    std::string error_message;
    const std::optional<ProfessionPoints> custom = ProfessionPoints::create({ 0, 100, 25, 16, 8 }, error_message);
    ASSERT_TRUE(custom.has_value()) << error_message;
    EXPECT_EQ(class_catalog::find_standard_class_with_points(*custom), nullptr);
}
