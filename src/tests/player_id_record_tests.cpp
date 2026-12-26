#include "../storage_fs/tests/storage_fixture.h"
#include "player_id_record.h"
#include "rots/storage_fs/player_id_counter.h"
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

using rots::domain_ids::PersistentId;
using rots::storage_fs::AtomicFileStore;
using rots::storage_fs::HIGHEST_PLAYER_ID;
using rots::storage_fs::PlayerIdCounter;
using rots::storage_ports::StoreError;
using rots::storage_ports::StoreResult;

// Gives the server's functions and the storage's counter one folder, which has the server's misc.
class PlayerIdRecordAndCounter : public rots::storage_fs::testing_support::ScratchTree {
protected:
    void SetUp() override
    {
        ScratchTree::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        record_path = root / player_id_record::FILE_PATH;
        std::error_code error;
        ASSERT_TRUE(std::filesystem::create_directory(record_path.parent_path(), error)) << error.message();
    }

    static void expect_id(const StoreResult<PersistentId>& result, std::uint64_t expected)
    {
        ASSERT_TRUE(result) << "Failed with StoreError " << static_cast<int>(*result.error());
        EXPECT_EQ(result.value()->value(), expected);
    }

    std::filesystem::path record_path; // Where the server keeps its record under root.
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

TEST_F(PlayerIdRecordAndCounter, EachReadsWhatTheOtherWroteLast)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_TRUE(counter.raise_to(PersistentId { 900u }));
    EXPECT_EQ(player_id_record::recall(record_path), 900);
    expect_id(counter.allocate(), 901);
    EXPECT_EQ(player_id_record::recall(record_path), 901);

    ASSERT_TRUE(player_id_record::remember(record_path, 950));
    expect_id(counter.highest(), 950);
    expect_id(counter.allocate(), 951);
    EXPECT_EQ(player_id_record::recall(record_path), 951);

    // Neither lowers what the other recorded.
    ASSERT_TRUE(player_id_record::remember(record_path, 7));
    expect_id(counter.highest(), 951);
    ASSERT_TRUE(counter.raise_to(PersistentId { 8u }));
    EXPECT_EQ(player_id_record::recall(record_path), 951);
}

TEST_F(PlayerIdRecordAndCounter, TheCounterContinuesARecordTheServerStarted)
{
    ASSERT_TRUE(player_id_record::remember(record_path, 42));
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_id(counter.highest(), 42);
    const std::string written_by_server = bytes(player_id_record::FILE_PATH);
    ASSERT_TRUE(counter.raise_to(PersistentId { 42u }));
    EXPECT_EQ(bytes(player_id_record::FILE_PATH), written_by_server);
    expect_id(counter.allocate(), 43);

    // Both write the same number as the same bytes.
    const std::string written_by_counter = bytes(player_id_record::FILE_PATH);
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(record_path, error)) << error.message();
    ASSERT_TRUE(player_id_record::remember(record_path, 43));
    EXPECT_EQ(bytes(player_id_record::FILE_PATH), written_by_counter);
}

TEST_F(PlayerIdRecordAndCounter, BothStopAtTheSameLimit)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    constexpr long LIMIT = std::numeric_limits<std::int32_t>::max() - 1;
    ASSERT_TRUE(counter.raise_to(PersistentId { HIGHEST_PLAYER_ID }));
    EXPECT_EQ(player_id_record::recall(record_path), LIMIT);

    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(record_path, error)) << error.message();
    ASSERT_TRUE(player_id_record::remember(record_path, LIMIT));
    expect_id(counter.highest(), HIGHEST_PLAYER_ID);

    EXPECT_FALSE(player_id_record::remember(record_path, LIMIT + 1));
    EXPECT_FALSE(counter.raise_to(PersistentId { HIGHEST_PLAYER_ID + 1 }));
    EXPECT_EQ(player_id_record::recall(record_path), LIMIT);
    expect_id(counter.highest(), HIGHEST_PLAYER_ID);
}

TEST_F(PlayerIdRecordAndCounter, BothCallTheSameRecordsDamagedAndEitherRepairsThem)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    for (const std::string text : { "", "0", "0\n", "abc", "-5", "12x", "12 13", "2147483647", "4294967297", "99999999999" }) {
        SCOPED_TRACE(text);
        std::ofstream(record_path, std::ios::trunc) << text;
        EXPECT_EQ(player_id_record::recall(record_path), 0);
        const StoreResult<PersistentId> damaged = counter.highest();
        ASSERT_FALSE(damaged);
        EXPECT_EQ(*damaged.error(), StoreError::CORRUPT_DATA);
        ASSERT_TRUE(counter.raise_to(PersistentId { 7u }));
        EXPECT_EQ(player_id_record::recall(record_path), 7);

        std::ofstream(record_path, std::ios::trunc) << text;
        ASSERT_TRUE(player_id_record::remember(record_path, 9));
        expect_id(counter.highest(), 9);
    }
}

TEST_F(PlayerIdRecordAndCounter, TheFirstRecordOfTheCounterIsOneTheServerAccepts)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_TRUE(counter.raise_to(PersistentId { 0u }));
    EXPECT_EQ(player_id_record::recall(record_path), 1);
    expect_id(counter.allocate(), 2);
    EXPECT_EQ(player_id_record::recall(record_path), 2);
}

TEST_F(PlayerIdRecordAndCounter, BothReadLeadingZerosAsDecimal)
{
    AtomicFileStore store(root, *this);
    const PlayerIdCounter counter(store);
    std::ofstream(record_path, std::ios::trunc) << "0010\n";
    EXPECT_EQ(player_id_record::recall(record_path), 10);
    expect_id(counter.highest(), 10);
}
