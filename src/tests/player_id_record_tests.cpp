#include "player_id_record.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>

namespace {

// The record's file name, in the test's own folder.
constexpr char RECORD[] = "record";

// Gives each test an empty folder of its own as the working directory.
class PlayerIdRecord : public testing::Test {
private:
    // Holds the record.
    rots_tests::TemporaryWorkingDirectory m_directory;
};

} // namespace

TEST_F(PlayerIdRecord, RemembersTheHighestIdAndNeverALowerOne)
{
    EXPECT_EQ(player_id_record::recall(RECORD), 0);
    EXPECT_TRUE(player_id_record::remember(RECORD, 900));
    EXPECT_TRUE(player_id_record::remember(RECORD, 42));
    EXPECT_EQ(player_id_record::recall(RECORD), 900);
    EXPECT_TRUE(player_id_record::remember(RECORD, 901));
    EXPECT_EQ(player_id_record::recall(RECORD), 901);
}

TEST_F(PlayerIdRecord, TreatsADamagedRecordAsNone)
{
    for (const std::string text : { "", "abc", "-5", "12x", "12 13", "2147483647", "99999999999" }) {
        std::ofstream(RECORD, std::ios::trunc) << text;
        EXPECT_EQ(player_id_record::recall(RECORD), 0) << text;
        EXPECT_TRUE(player_id_record::remember(RECORD, 7)) << text;
        EXPECT_EQ(player_id_record::recall(RECORD), 7) << text;
    }
}

TEST_F(PlayerIdRecord, KeepsTheOldRecordWhenTheNewIdLeavesNoneToFollow)
{
    ASSERT_TRUE(player_id_record::remember(RECORD, 900));

    EXPECT_FALSE(player_id_record::remember(RECORD, std::numeric_limits<std::int32_t>::max()));

    EXPECT_EQ(player_id_record::recall(RECORD), 900);
}

TEST_F(PlayerIdRecord, ReportsARecordItCannotWriteAndLeavesNothingBehind)
{
    EXPECT_FALSE(player_id_record::remember("missing/record", 7));

    // A folder in the record's place cannot be replaced by a file.
    std::error_code error;
    std::filesystem::create_directories("folder/inside", error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(player_id_record::remember("folder", 7));
    EXPECT_FALSE(std::filesystem::exists("folder.tmp", error));
}
