#include "../db.h"
#include "operational_test_root.h"
#include "scoped_global.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

extern player_index_element* player_table;
extern int top_of_p_table;
extern crime_record_type* crime_record;
extern int num_of_crimes;
extern std::FILE* crime_file;
extern void* create_pointer;
void boot_crimes();

namespace {

using rots_tests::ScopedGlobal;
using namespace std::string_literals;

// A 16-byte record: time, offender 513, victim 32767, code, witness 42 and type.
const std::string FIRST_CRIME = "\x04\x03\x02\x01\x01\x02\xff\x7f"
                                "\x78\x56\x34\x12\x2a\x00\xfc\xff"s;

// Resolve stored crime IDs against a private player index and restore the previous crime list.
class LegacyCrime : public testing::Test {
protected:
    OperationalTestRoot sandbox; // Owns the temporary misc directory.
    std::array<player_index_element, 4> players { }; // Index order differs from stored IDs.
    std::array<std::string, 4> names { "leaf", "reed", "birch", "ash" }; // Negative IDs trigger name lookup.
    ScopedGlobal<player_index_element*> table { player_table, players.data() }; // Borrow fixture entries.
    ScopedGlobal<int> last_player { top_of_p_table, 3 }; // Limit lookup to the fixture.
    ScopedGlobal<crime_record_type*> records { crime_record, nullptr }; // Isolate loader allocation.
    ScopedGlobal<int> count { num_of_crimes, 99 }; // Detect stale counts even on empty input.
    ScopedGlobal<std::FILE*> handle { crime_file, nullptr }; // Preserve any existing handle.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restore the CREATE scratch pointer.

    void SetUp() override
    {
        testing::Test::SetUp();
        ASSERT_TRUE(sandbox.enter());
        for (std::size_t index = 0; index < players.size(); ++index) {
            players[index].name = names[index].data();
        }
        players[0].idnum = 32767;
        players[1].idnum = 42;
        players[2].idnum = 513;
        players[3].idnum = 17;
        players[3].flags = PLR_DELETED;
    }

    void TearDown() override
    {
        std::free(crime_record);
        crime_record = nullptr;
        testing::Test::TearDown();
    }

    // Require the same single file and all its bytes, including any ignored tail.
    void check_file(const std::string& expected)
    {
        std::error_code error;
        std::filesystem::directory_iterator entry("misc", error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NE(entry, std::filesystem::directory_iterator { });
        EXPECT_EQ(entry->path().filename(), "crimelist");
        entry.increment(error);
        EXPECT_FALSE(error) << error.message();
        EXPECT_EQ(entry, std::filesystem::directory_iterator { });

        std::ifstream input("misc/crimelist", std::ios::binary);
        ASSERT_TRUE(input);
        const std::string bytes(std::istreambuf_iterator<char> { input }, { });
        ASSERT_EQ(bytes, expected);
    }

    // Require a silent load that closes the file and leaves the original bytes intact.
    void load(const std::string& bytes, int expected_count)
    {
        std::ofstream output("misc/crimelist", std::ios::binary);
        output << bytes;
        output.close();
        ASSERT_TRUE(output);
        ASSERT_NO_FATAL_FAILURE(check_file(bytes));

        testing::internal::CaptureStderr();
        boot_crimes();
        EXPECT_TRUE(testing::internal::GetCapturedStderr().empty());
        EXPECT_EQ(crime_file, nullptr);
        ASSERT_EQ(num_of_crimes, expected_count);
        if (expected_count > 0) {
            ASSERT_NE(crime_record, nullptr);
        }
        check_file(bytes);
    }
};

TEST_F(LegacyCrime, AnnouncesCreationButLeavesMissingHistoryAbsent)
{
    std::error_code error;
    ASSERT_TRUE(std::filesystem::is_empty("misc", error)) << error.message();
    testing::internal::CaptureStderr();
    boot_crimes();
    const auto diagnostic = testing::internal::GetCapturedStderr();

    EXPECT_NE(diagnostic.find(" :: Crime file does not exist, creating it."), std::string::npos);
    EXPECT_EQ(num_of_crimes, 0);
    EXPECT_EQ(crime_file, nullptr);
    EXPECT_TRUE(std::filesystem::is_empty("misc", error)) << error.message();
}

TEST_F(LegacyCrime, ReadsAnEmptyFileWithoutAnnouncingCreation)
{
    load("", 0);
}

TEST_F(LegacyCrime, ReadsOnlyCompleteRowsInOrderAndLeavesStoredIdsAndTailIntact)
{
    // Deleted offender 17, absent victim 99, and the smallest signed witness ID.
    const auto second = "\xfe\xff\xff\xff\x11\x00\x63\x00"
                        "\xf9\xff\xff\xff\x00\x80\x02\x01"s;
    const auto bytes = FIRST_CRIME + second + "\x80\x00\x03"s;
    ASSERT_NO_FATAL_FAILURE(load(bytes, 2));

    EXPECT_EQ(crime_record[0].crime_time, 0x01020304);
    EXPECT_EQ(crime_record[0].criminal, 2);
    EXPECT_EQ(crime_record[0].victim, 0);
    EXPECT_EQ(crime_record[0].crime, 0x12345678);
    EXPECT_EQ(crime_record[0].witness, 1);
    EXPECT_EQ(crime_record[0].witness_type, -4);
    EXPECT_EQ(crime_record[1].crime_time, -2);
    EXPECT_EQ(crime_record[1].criminal, -1);
    EXPECT_EQ(crime_record[1].victim, -1);
    EXPECT_EQ(crime_record[1].crime, -7);
    EXPECT_EQ(crime_record[1].witness, -1);
    EXPECT_EQ(crime_record[1].witness_type, 258);
}

TEST_F(LegacyCrime, ResolvesEachRoleAgainWhenThePlayerIndexChanges)
{
    players[0].idnum = 42;
    players[1].idnum = 513;
    players[2].idnum = 32767;
    players[2].flags = PLR_DELETED;
    ASSERT_NO_FATAL_FAILURE(load(FIRST_CRIME, 1));

    EXPECT_EQ(crime_record[0].criminal, 1);
    EXPECT_EQ(crime_record[0].victim, -1);
    EXPECT_EQ(crime_record[0].witness, 0);
}

} // namespace
