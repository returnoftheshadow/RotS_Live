#include "rots/persistence_codec/legacy_player_id.h"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

namespace {
using namespace rots::persistence_codec;

constexpr auto FOUND = LegacyIdStatus::FOUND;
constexpr auto MISSING = LegacyIdStatus::MISSING;
constexpr auto DAMAGED = LegacyIdStatus::DAMAGED;

struct TextCase {
    std::string text; // The whole file.
    LegacyIdStatus status = MISSING; // Expected result.
    std::int64_t id = 0; // Expected ID.
};

void expect_ids(const std::vector<TextCase>& cases)
{
    for (const TextCase& text_case : cases) {
        const LegacyPlayerId found = find_legacy_player_id(text_case.text);
        EXPECT_EQ(found.status, text_case.status) << text_case.text;
        EXPECT_EQ(found.id, text_case.id) << text_case.text;
    }
}

TEST(LegacyPlayerId, ReadsTheFirstNumberOnTheFirstIdLine)
{
    const std::int64_t largest = std::numeric_limits<std::int64_t>::max();
    const std::int64_t smallest = std::numeric_limits<std::int64_t>::min();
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
        { "idnum       " + std::to_string(largest) + "\n", FOUND, largest },
        { "idnum       " + std::to_string(smallest) + "\n", FOUND, smallest } });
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
