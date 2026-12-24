#include "rots/storage_keys/player_file_name.h"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <vector>

namespace {
using namespace rots::storage_keys;

constexpr std::uint64_t LARGEST_ID = std::numeric_limits<std::uint64_t>::max();

struct NameCase {
    std::string file; // The whole file name.
    PlayerFileFields fields = PlayerFileFields::NONE; // Expected form.
    std::uint64_t id = 0; // Expected ID.
    bool overflowed = false; // Whether the ID does not fit.
};

TEST(StorageKeysPlayerFileName, ReportsTheFactsOfEachForm)
{
    const auto numbers = PlayerFileFields::NUMBERS;
    const auto gaps = PlayerFileFields::NUMBERS_WITH_GAPS;
    const auto other = PlayerFileFields::OTHER;
    const std::vector<NameCase> cases {
        { "bob" },
        { "bob.30.1.500.1700000000.0", numbers, 500 },
        { "bob.1.2.0042.4.5", numbers, 42 },
        { "bob.1.2.0.4.5", numbers, 0 },
        { "bob.1.2.3000000000.4.5", numbers, 3000000000u },
        { "bob.1.2.9223372036854775807.4.5", numbers, 9223372036854775807u },
        { "bob.1.2.9223372036854775808.4.5", numbers, 9223372036854775808u },
        { "bob.1.2." + std::to_string(LARGEST_ID) + ".4.5", numbers, LARGEST_ID },
        { "bob.1.2.18446744073709551616.4.5", numbers, 0, true },
        { "bob..5.3.77.12", gaps, 3 },
        { "bob.1.2..4.5", gaps, 0 },
        { "bob.1.2.3.4.", gaps, 3 },
        { "bob.....", gaps, 0 },
        { "bob.x.y.42.z.w", other, 42 },
        { "bob..y.42.z.w", other, 42 },
        { "bob.1.2.42.4.-5", other, 42 },
        { "bob.1.2.-42.4.5", other, 0 },
        { "bob.1.2.+42.4.5", other, 0 },
        { "bob.1.2.42x.4.5", other, 0 },
        { "bob.1.2. 42.4.5", other, 0 },
        // The number alone would fit, so this is not an overflow.
        { "bob.1.2.9223372036854775808x.4.5", other, 0 },
        { "bob.1.2.99999999999999999999x.4.5", other, 0, true },
    };
    for (const NameCase& name_case : cases) {
        const std::optional<LegacyPlayerFileName> parsed = parse_player_file_name(name_case.file);
        ASSERT_TRUE(parsed) << name_case.file;
        EXPECT_EQ(parsed->name, "bob") << name_case.file;
        EXPECT_EQ(parsed->fields, name_case.fields) << name_case.file;
        EXPECT_EQ(parsed->indexed_id, name_case.id) << name_case.file;
        EXPECT_EQ(parsed->id_overflowed, name_case.overflowed) << name_case.file;
    }
}

TEST(StorageKeysPlayerFileName, LeavesJudgingTheNameToTheCaller)
{
    const std::string long_name(300, 'a');
    for (const std::string name : { std::string("Bob"), std::string("a b"), long_name }) {
        const std::optional<LegacyPlayerFileName> parsed = parse_player_file_name(name + ".1.2.3.4.5");
        ASSERT_TRUE(parsed) << name;
        EXPECT_EQ(parsed->name, name);
    }
}

TEST(StorageKeysPlayerFileName, RefusesNamesOfNeitherForm)
{
    for (const std::string file : { "", ".", ".bob", ".1.2.3.4.5", "bob.", "bob.bak", "bob.1.2.3.4",
             "bob.1.2.3.4.5.6", "bob.1.2.3.4.5." }) {
        EXPECT_FALSE(parse_player_file_name(file)) << file;
    }
}

TEST(StorageKeysPlayerFileName, TheGameTakesEmptyNumbersExceptTheLast)
{
    for (const std::string file : { "bob.30.1.500.1700000000.0", "bob..5.3.77.12", "bob.1..3.4.5",
             "bob.1.2..4.5", "bob.1.2.3..5", "bob.....5" }) {
        EXPECT_TRUE(is_saved_version(file, "bob")) << file;
        EXPECT_FALSE(is_saved_version(file, "bo")) << file;
        EXPECT_FALSE(is_saved_version(file, "Bob")) << file;
    }

    for (const std::string file : { "", "bob", "bob.", "bob.1.2.3.4.", "bob.....", "bob.1.2.3.4",
             "bob.1.2.3.4.5.6", "bob.x.2.3.4.5", "bob.1.2.3.4.-5", "bob.bak" }) {
        EXPECT_FALSE(is_saved_version(file, "bob")) << file;
    }
}

} // namespace
