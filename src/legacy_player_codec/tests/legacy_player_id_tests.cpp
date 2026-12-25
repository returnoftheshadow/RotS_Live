#include "rots/legacy_player_codec/legacy_player_id.h"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

namespace {
using namespace rots::legacy_player_codec;

constexpr LegacyIdStatus FOUND = LegacyIdStatus::FOUND;
constexpr LegacyIdStatus MISSING = LegacyIdStatus::MISSING;
constexpr LegacyIdStatus DAMAGED = LegacyIdStatus::DAMAGED;

// One legacy player-file input and the ID lookup result expected from it.
struct TextCase {
    // Complete legacy player file text passed to find_legacy_player_id.
    std::string text;
    // Lookup status expected when scanning text for an idnum entry.
    LegacyIdStatus expected_status = MISSING;
    // Parsed numeric ID expected when expected_status is FOUND; zero otherwise.
    std::int64_t expected_id = 0;
};

// Expects find_legacy_player_id to produce each case's expected status and numeric ID.
void expect_ids(const std::vector<TextCase>& cases)
{
    for (const TextCase& text_case : cases) {
        const LegacyPlayerId found = find_legacy_player_id(text_case.text);
        EXPECT_EQ(found.status, text_case.expected_status) << text_case.text;
        EXPECT_EQ(found.id, text_case.expected_id) << text_case.text;
    }
}

TEST(LegacyPlayerId, ReadsTheFirstNumberOnTheFirstIdLine)
{
    const std::int64_t largest = std::numeric_limits<std::int64_t>::max();
    const std::int64_t smallest = std::numeric_limits<std::int64_t>::min();
    const std::string largest_text = std::to_string(largest);
    const std::string smallest_text = std::to_string(smallest);
    expect_ids({ { "#player\nname        Bob\nidnum       42\nend\n", FOUND, 42 },
        { "idnum       42", FOUND, 42 },
        { "idnum       42\r\nend\r\n", FOUND, 42 },
        { "idnum       \t 42 trailing\n", FOUND, 42 },
        { "idnum       +42\n", FOUND, 42 },
        { "idnum       -42\n", FOUND, -42 },
        { "idnum       0\n", FOUND, 0 },
        { "idnum       42x\n", FOUND, 42 },
        { "idnum\t      42\n", FOUND, 42 },
        { "idnum       1\nidnum       2\n", FOUND, 1 },
        { "idnum       " + largest_text + "\n", FOUND, largest },
        { "idnum       " + smallest_text + "\n", FOUND, smallest } });
}

TEST(LegacyPlayerId, TellsADamagedIdFromAMissingOne)
{
    expect_ids({ { "", MISSING }, { "\n\n", MISSING }, { "name        Bob\nend\n", MISSING },
        { "end\nidnum       42\n", MISSING },
        { "idnum 42\n", MISSING }, // Too short to hold a padded key.
        { "idnumber    42\n", MISSING },
        { "idnumidnumid 42\n", MISSING }, // The key fills its whole width.
        { "idnum       \n", DAMAGED }, { "idnum       x\n", DAMAGED },
        { "idnum       +-42\n", DAMAGED }, { "idnum       +\n", DAMAGED },
        { "idnum       9223372036854775808\n", DAMAGED },
        { "idnum       9223372036854775808x\n", DAMAGED },
        { "idnum       -9223372036854775809\n", DAMAGED },
        // A later line is not trusted in its place.
        { "idnum       x\nidnum       42\n", DAMAGED } });
}

TEST(LegacyPlayerId, IgnoresLinesInsideADescription)
{
    const std::string fake = "idnum       1\nend\n";
    expect_ids({ { "description\n" + fake + "last~\nidnum       42\n", FOUND, 42 },
        { "description first\n" + fake + "~\nidnum       42\n", FOUND, 42 },
        { "description one line~\nidnum       42\n", FOUND, 42 },
        { "description\n" + fake, MISSING } });
}

} // namespace
