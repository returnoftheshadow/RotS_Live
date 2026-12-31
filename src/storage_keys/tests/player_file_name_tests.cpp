#include "rots/storage_keys/player_file_name.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace rots::storage_keys;

// Maximum uint64_t value used to test ID parsing boundaries.
constexpr std::uint64_t LARGEST_ID = std::numeric_limits<std::uint64_t>::max();
// Maximum int64_t value used to test saved_at parsing boundaries.
constexpr std::int64_t LARGEST_SAVED_AT = std::numeric_limits<std::int64_t>::max();

// Expected parse_player_file_name outcome for one legacy filename input.
struct NameCase {
    std::string file; // The whole file name.
    PlayerFileFields fields = PlayerFileFields::NONE; // Expected form.
    std::uint64_t id = 0; // Expected ID.
    bool overflowed = false; // Whether the ID does not fit.
    std::int64_t saved_at = 0; // Expected Unix save time.
};

TEST(StorageKeysPlayerFileName, ReportsTheFactsOfEachForm)
{
    const PlayerFileFields numbers = PlayerFileFields::NUMBERS;
    const PlayerFileFields gaps = PlayerFileFields::NUMBERS_WITH_GAPS;
    const PlayerFileFields other = PlayerFileFields::OTHER;
    const std::vector<NameCase> cases {
        { "bob" },
        { "bob.30.1.500.1700000000.0", numbers, 500, false, 1700000000 },
        { "bob.1.2.0042.4.5", numbers, 42, false, 4 },
        { "bob.1.2.0.4.5", numbers, 0, false, 4 },
        { "bob.1.2.3000000000.4.5", numbers, 3000000000u, false, 4 },
        { "bob.1.2.9223372036854775807.4.5", numbers, 9223372036854775807u, false, 4 },
        { "bob.1.2.9223372036854775808.4.5", numbers, 9223372036854775808u, false, 4 },
        { "bob.1.2." + std::to_string(LARGEST_ID) + ".4.5", numbers, LARGEST_ID, false, 4 },
        { "bob.1.2.18446744073709551616.4.5", numbers, 0, true, 4 },
        { "bob..5.3.77.12", gaps, 3, false, 77 },
        { "bob.1.2..4.5", gaps, 0, false, 4 },
        { "bob.1.2.3..5", gaps, 3, false, 0 },
        { "bob.1.2.3.4.", gaps, 3, false, 4 },
        { "bob.....", gaps, 0, false, 0 },
        { "bob.x.y.42.z.w", other, 42, false, 0 },
        { "bob..y.42.z.w", other, 42, false, 0 },
        { "bob.1.2.42.4.-5", other, 42, false, 4 },
        { "bob.1.2.-42.4.5", other, 0, false, 4 },
        { "bob.1.2.+42.4.5", other, 0, false, 4 },
        { "bob.1.2.42x.4.5", other, 0, false, 4 },
        { "bob.1.2. 42.4.5", other, 0, false, 4 },
        { "bob.1.2.3.-1700000000.5", other, 3, false, 0 },
        { "bob.1.2.3.+1700000000.5", other, 3, false, 0 },
        { "bob.1.2.3.1700000000x.5", other, 3, false, 0 },
        { "bob.1.2.3. 1700000000.5", other, 3, false, 0 },
        { "bob.1.2.3." + std::to_string(LARGEST_SAVED_AT) + ".5", numbers, 3, false, LARGEST_SAVED_AT },
        { "bob.1.2.3.9223372036854775808.5", numbers, 3, false, 0 },
        // The number alone would fit, so this is not an overflow.
        { "bob.1.2.9223372036854775808x.4.5", other, 0, false, 4 },
        { "bob.1.2.99999999999999999999x.4.5", other, 0, true, 4 },
    };
    for (const NameCase& name_case : cases) {
        const std::optional<LegacyPlayerFileName> parsed = parse_player_file_name(name_case.file);
        ASSERT_TRUE(parsed) << name_case.file;
        EXPECT_EQ(parsed->name, "bob") << name_case.file;
        EXPECT_EQ(parsed->fields, name_case.fields) << name_case.file;
        EXPECT_EQ(parsed->indexed_id, name_case.id) << name_case.file;
        EXPECT_EQ(parsed->id_overflowed, name_case.overflowed) << name_case.file;
        EXPECT_EQ(parsed->saved_at, name_case.saved_at) << name_case.file;
    }
}

TEST(StorageKeysPlayerFileName, LeavesJudgingTheNameToTheCaller)
{
    const std::string long_name(300, 'a');
    const std::vector<std::string> names { "Bob", "a b", long_name };
    for (const std::string& name : names) {
        const std::optional<LegacyPlayerFileName> parsed = parse_player_file_name(name + ".1.2.3.4.5");
        ASSERT_TRUE(parsed) << name;
        EXPECT_EQ(parsed->name, name);
    }
}

TEST(StorageKeysPlayerFileName, RefusesNamesOfNeitherForm)
{
    const std::array<std::string_view, 9> invalid_files {
        "", ".", ".bob", ".1.2.3.4.5", "bob.", "bob.bak", "bob.1.2.3.4",
        "bob.1.2.3.4.5.6", "bob.1.2.3.4.5."
    };
    for (const std::string_view file : invalid_files) {
        EXPECT_FALSE(parse_player_file_name(file)) << file;
    }
}

TEST(StorageKeysPlayerFileName, TheGameTakesEmptyNumbersExceptTheLast)
{
    const std::array<std::string_view, 6> valid_versions {
        "bob.30.1.500.1700000000.0", "bob..5.3.77.12", "bob.1..3.4.5",
        "bob.1.2..4.5", "bob.1.2.3..5", "bob.....5"
    };
    for (const std::string_view file : valid_versions) {
        EXPECT_TRUE(is_saved_version(file, "bob")) << file;
        EXPECT_FALSE(is_saved_version(file, "bo")) << file;
        EXPECT_FALSE(is_saved_version(file, "Bob")) << file;
    }

    const std::array<std::string_view, 10> invalid_versions {
        "", "bob", "bob.", "bob.1.2.3.4.", "bob.....", "bob.1.2.3.4",
        "bob.1.2.3.4.5.6", "bob.x.2.3.4.5", "bob.1.2.3.4.-5", "bob.bak"
    };
    for (const std::string_view file : invalid_versions) {
        EXPECT_FALSE(is_saved_version(file, "bob")) << file;
    }
}

} // namespace
