/* The statuses builders should not set on items and mobs (unsuitable_status.h): the editors'
 * warnings, and that the builder helps list only the suitable ones. */
#include "../unsuitable_status.h"
#include "../structs.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <string>

namespace {

using unsuitable_status::STATUS_COUNT;

constexpr int POISON = 11;
constexpr int BLIND = 21;
constexpr int CHASE_FLAG_NUMBER = 22;
constexpr int HUNT = 24;

obj_affected_type affect(int location, int modifier)
{
    obj_affected_type made {};
    made.location = location;
    made.modifier = modifier;
    return made;
}

std::string warning_for_item_status(int number)
{
    return unsuitable_status::item_warning(affect(APPLY_NONE, 0), affect(APPLY_BITVECTOR, number));
}

std::set<int> statuses_items_may_have()
{
    std::set<int> suitable;
    for (int number = 0; number < STATUS_COUNT; ++number) {
        if (warning_for_item_status(number).empty()) {
            suitable.insert(number);
        }
    }
    return suitable;
}

/* The numbers <line_pattern> captures between <start> and <end> in a file of the repository. */
std::set<int> numbers_listed(const char* file, const std::string& start, const std::string& end,
    const char* line_pattern)
{
    std::ifstream input(std::filesystem::path(__FILE__).parent_path() / "../.." / file);
    EXPECT_TRUE(input) << file;
    std::set<int> numbers;
    bool in_section = false;
    const std::regex pattern(line_pattern);
    for (std::string line; std::getline(input, line);) {
        if (!in_section) {
            in_section = line == start;
            continue;
        }
        if (line.rfind(end, 0) == 0) {
            break;
        }
        std::smatch found;
        if (std::regex_match(line, found, pattern)) {
            numbers.insert(std::stoi(found[1]));
        }
    }
    return numbers;
}

/* The two that would disagree if someone changed the list and forgot the helps, or the reverse. */
TEST(UnsuitableStatus, TheItemHelpAndGuideListExactlyTheSuitableOnes)
{
    EXPECT_EQ(statuses_items_may_have(),
        numbers_listed("lib/text/shap_tbl", "\"OBJ BITVECTOR\"", "#", "[A-Z_]+\\s+(\\d+)"));
    EXPECT_EQ(statuses_items_may_have(),
        numbers_listed("docs/shape_object.md", "The affect-bit reference:", "Use the following", "\\| (\\d+) \\|.*"));
}

/* Live items have these; nobody working on one should be warned. */
TEST(UnsuitableStatus, StatusesOnLiveItemsAreSuitable)
{
    for (const int status : { AFF_INFRARED, AFF_DETECT_MAGIC, AFF_INVISIBLE, AFF_DETECT_INVISIBLE, AFF_SWIM }) {
        int number = 0;
        while (1 << number != status) {
            ++number;
        }
        EXPECT_EQ("", warning_for_item_status(number)) << number;
    }
}

TEST(UnsuitableStatus, AnItemWarningNamesTheStatusAndWhatToUseInstead)
{
    EXPECT_EQ("Warning: POISON is not meant for items. For poison use 27, the spell.\n\rIt is set anyway.\n\r",
        warning_for_item_status(POISON));
    EXPECT_EQ("Warning: HUNT is not meant for items.\n\rIt is set anyway.\n\r", warning_for_item_status(HUNT));
}

TEST(UnsuitableStatus, AnItemWarningComesOnlyWhenTheStatusIsNewlySet)
{
    const obj_affected_type poison = affect(APPLY_BITVECTOR, POISON);
    EXPECT_EQ("", unsuitable_status::item_warning(poison, poison)) << "typed again";
    EXPECT_NE("", unsuitable_status::item_warning(affect(APPLY_BITVECTOR, 1), poison)) << "changed";
    EXPECT_EQ("", unsuitable_status::item_warning(poison, affect(APPLY_NONE, 0))) << "taken off";
    EXPECT_EQ("", unsuitable_status::item_warning(affect(APPLY_NONE, 0), affect(APPLY_OB, POISON))) << "+11 OB";
}

TEST(UnsuitableStatus, NumbersThatAreNoStatusGiveNoWarning)
{
    for (const int number : { -1, STATUS_COUNT, 1000 }) {
        EXPECT_EQ("", warning_for_item_status(number)) << number;
    }
}

TEST(UnsuitableStatus, AMobGivenHuntIsToldOfChase)
{
    ASSERT_EQ(MOB_CHASE, 1 << CHASE_FLAG_NUMBER) << "the warning names this number";
    EXPECT_EQ("Warning: HUNT is not meant for mobs. To chase, use CHASE: 22 in the /5 menu.\n\rIt is set anyway.\n\r",
        unsuitable_status::mob_warning(0, AFF_HUNT));
}

TEST(UnsuitableStatus, AMobIsWarnedOfHarmfulStatusesOnly)
{
    std::set<int> warned;
    for (int number = 0; number < STATUS_COUNT; ++number) {
        if (!unsuitable_status::mob_warning(0, static_cast<long>(1u << number)).empty()) {
            warned.insert(number);
        }
    }
    // charm, poison, bash, blind, hunt, waiting, waitwheel, haze
    EXPECT_EQ((std::set<int> { 5, POISON, 17, BLIND, HUNT, 26, 27, 30 }), warned);
}

TEST(UnsuitableStatus, AMobWarningComesOnlyForNewStatuses)
{
    EXPECT_EQ("", unsuitable_status::mob_warning(AFF_HUNT, AFF_HUNT | AFF_INFRARED));
    EXPECT_EQ("", unsuitable_status::mob_warning(AFF_HUNT, 0));
    EXPECT_NE("", unsuitable_status::mob_warning(AFF_HUNT, AFF_HUNT | AFF_BLIND));
}

/* The warnings fit the 78 columns the game keeps to. */
TEST(UnsuitableStatus, EveryWarningFitsTheScreen)
{
    for (int number = 0; number < STATUS_COUNT; ++number) {
        for (const std::string& text : { warning_for_item_status(number),
                 unsuitable_status::mob_warning(0, static_cast<long>(1u << number)) }) {
            EXPECT_LE(text.find('\n') == std::string::npos ? 0u : text.find('\n'), 78u) << text;
        }
    }
}

} // namespace
