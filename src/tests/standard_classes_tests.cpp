#include "standard_classes.h"

#include "rots/text_formatting/ascii.h"
#include "char_utils.h"
#include "owned_character.h"
#include "profession_points.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace {

// The letter and name a test expects for one standard class, written out apart from the registry.
struct NamedClass {
    // The letter a player types at the creation menu.
    char letter;
    // The name the lookups report for that letter.
    std::string_view name;
};

// Every standard class by letter and name.
constexpr NamedClass NAMED_CLASSES[] = { { 'm', "Mage" }, { 't', "Mystic" }, { 'r', "Ranger" },
    { 'w', "Warrior" }, { 'n', "Conjurer" }, { 'i', "Wizard" }, { 'h', "Healer" },
    { 's', "Swashbuckler" }, { 'b', "Barbarian" }, { 'a', "Adventurer" } };

} // namespace

TEST(StandardClasses, EveryDefinitionPassesTheCheckIntoTheRegistry)
{
    const StandardClassList& classes = standard_classes();
    EXPECT_EQ(classes.size(), std::size(NAMED_CLASSES));
}

TEST(StandardClasses, LettersAreLowerCaseAndUniqueAndNamesAndPointsAreUnique)
{
    const StandardClassList& classes = standard_classes();
    for (std::size_t first_index = 0; first_index < classes.size(); ++first_index) {
        const StandardClass& first = classes[first_index];
        EXPECT_TRUE(ascii::is_alpha(first.letter)) << first.name;
        EXPECT_EQ(ascii::to_lower(first.letter), first.letter) << first.name;

        for (std::size_t second_index = first_index + 1; second_index < classes.size(); ++second_index) {
            const StandardClass& second = classes[second_index];
            EXPECT_NE(first.letter, second.letter) << first.name << " and " << second.name;
            EXPECT_FALSE(ascii::equals_ignoring_case(first.name, second.name)) << first.name;

            // Two classes with the same points would make the name a character's points match
            // depend on table order.
            bool same_points = true;
            for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
                if (first.points.points(profession) != second.points.points(profession)) {
                    same_points = false;
                }
            }
            EXPECT_FALSE(same_points) << first.name << " and " << second.name;
        }
    }
}

TEST(StandardClasses, FindStandardClassFindsEveryMenuLetter)
{
    for (const NamedClass& named_class : NAMED_CLASSES) {
        const StandardClass* const standard_class = find_standard_class(named_class.letter);
        ASSERT_NE(standard_class, nullptr) << named_class.letter;
        EXPECT_EQ(standard_class->letter, named_class.letter);
        EXPECT_EQ(standard_class->name, named_class.name);
    }
}

TEST(StandardClasses, FindStandardClassIsNullForALetterNoClassUses)
{
    EXPECT_EQ(find_standard_class('z'), nullptr);
    EXPECT_EQ(find_standard_class('o'), nullptr);
}

TEST(StandardClasses, AStandardClassCarriesItsPoints)
{
    const StandardClass* const wizard = find_standard_class('i');
    ASSERT_NE(wizard, nullptr);
    EXPECT_EQ(wizard->points.points(PROF_MAGE), 121);
    EXPECT_EQ(wizard->points.points(PROF_CLERIC), 16);
    EXPECT_EQ(wizard->points.points(PROF_RANGER), 9);
    EXPECT_EQ(wizard->points.points(PROF_WARRIOR), 4);
    EXPECT_EQ(wizard->points.total(), CREATION_POINT_BUDGET);
}

TEST(StandardClasses, FindStandardClassMatchingFindsEachStandardClass)
{
    for (const NamedClass& named_class : NAMED_CLASSES) {
        owned_character character;
        const StandardClass* const standard_class = find_standard_class(named_class.letter);
        ASSERT_NE(standard_class, nullptr) << named_class.letter;
        set_profession_points(*character, standard_class->points);

        const StandardClass* const matched = find_standard_class_matching(*character);
        EXPECT_EQ(matched, standard_class) << named_class.letter;
    }
}

TEST(StandardClasses, FindStandardClassMatchingIsNullForACustomSplit)
{
    owned_character character;
    ProfessionPoints::Split split {};
    split[PROF_MAGE] = 70;
    split[PROF_CLERIC] = 20;
    split[PROF_WARRIOR] = 60;
    std::string error_message;
    const std::optional<ProfessionPoints> points = ProfessionPoints::create(split, error_message);
    ASSERT_TRUE(points.has_value()) << error_message;
    set_profession_points(*character, *points);

    const StandardClass* const matched = find_standard_class_matching(*character);
    EXPECT_EQ(matched, nullptr);
}

TEST(StandardClasses, FindStandardClassNamedIgnoresCaseAndRefusesOtherNames)
{
    const StandardClass* const barbarian = find_standard_class('b');
    ASSERT_NE(barbarian, nullptr);

    for (const std::string_view spelling : { "Barbarian", "barbarian", "BARBARIAN" }) {
        EXPECT_EQ(find_standard_class_named(spelling), barbarian) << spelling;
    }
    EXPECT_EQ(find_standard_class_named("necromancer"), nullptr);
    EXPECT_EQ(find_standard_class_named("barbarians"), nullptr);
    EXPECT_EQ(find_standard_class_named(""), nullptr);
}

TEST(StandardClasses, FindStandardClassMatchingIsNullWithoutProfessionData)
{
    owned_character character;
    char_prof_data* const profession_data = character->profs;
    character->profs = nullptr;

    testing::internal::CaptureStderr();
    const StandardClass* const matched = find_standard_class_matching(*character);
    const std::string log_output = testing::internal::GetCapturedStderr();
    character->profs = profession_data;

    EXPECT_EQ(matched, nullptr);
    // The test character has no name, so the log line names it with the placeholder.
    EXPECT_NE(log_output.find(utils::UNNAMED_CHARACTER_NAME), std::string::npos) << log_output;
}
