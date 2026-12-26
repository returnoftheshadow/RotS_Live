#include "rots/storage_fs/player_id_counter.h"
#include "storage_fixture.h"
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using rots::diagnostic_log::Severity;
using rots::domain_ids::PersistentId;
namespace disk = std::filesystem;

// The folder that holds the record.
constexpr std::string_view RECORD_FOLDER = "misc";
// Where a write of the record that never finished leaves its files.
constexpr std::string_view UNFINISHED_WRITE = "misc/.rots-txn-highest_player_id";
// The highest ID that can be recorded, written out so that a wrong constant is noticed.
constexpr std::uint64_t LIMIT = 2147483646;

// Every kind of ID that cannot be recorded: the first ones above the limit, and ones that become
// small or negative when cut to 32 bits.
constexpr std::uint64_t TOO_HIGH[] = { LIMIT + 1, LIMIT + 2, 4294967295, 4294967297, UINT64_MAX };

// Texts that are not one decimal number from 1 to the limit.
std::vector<std::string> damaged_records()
{
    return {
        "", "\n", " \t\r\n", "abc", "-1", "-5\n", "0", "0\n", "00", " 000 ", "-0", "+0", "+5", "+ 5", "5+", "x12", "12x", "12 13", "12\n13\n", "12,000", "1.5", "0x10",
        "1e3", std::string("12\0", 3),
        // A byte order mark and a no-break space are not ASCII whitespace.
        "\xEF\xBB\xBF"
        "12",
        "\xC2\xA0"
        "12",
        "2147483647", "2147483648\n",
        // These read as 1 when cut to 32 or 64 bits.
        "4294967297", "18446744073709551617",
        "99999999999999999999999999",
        // The storage's own counter before it shared the game's.
        "2147483647 18446744071562067968\n"
    };
}

// Writes the record as another program would, and counts the warnings the code under test logs.
class PlayerIdCounterRecord : public testing_support::ScratchTree {
protected:
    void log(Severity severity, std::string_view message) noexcept override
    {
        if (severity == Severity::WARNING) {
            ++warnings;
        }
        ScratchTree::log(severity, message);
    }

    // Replaces the record with exactly this text, creating its folder if needed.
    void write_record(const std::string& text) const
    {
        std::error_code error;
        disk::create_directories(root / RECORD_FOLDER, error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream output(root / PlayerIdCounter::RECORD_PATH, std::ios::binary | std::ios::trunc);
        output << text;
        output.close();
        ASSERT_TRUE(output);
    }

    // Leaves an empty reservation, as a crash before the new bytes were written does.
    void leave_unfinished_write() const
    {
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(root / UNFINISHED_WRITE, error)) << error.message();
    }

    // Expects the record to hold exactly this text, with nothing else left in its folder.
    void expect_only_record(const std::string& text) const
    {
        EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), text);
        std::error_code error;
        const disk::directory_iterator entries(root / RECORD_FOLDER, error);
        ASSERT_FALSE(error) << error.message();
        EXPECT_EQ(std::distance(disk::begin(entries), disk::end(entries)), 1) << "The write left other files behind";
    }

    int warnings = 0; // How many warnings were logged since the test began or last cleared this.
};

template <class Value>
void expect_error(const StoreResult<Value>& result, StoreError expected)
{
    ASSERT_FALSE(result);
    EXPECT_EQ(*result.error(), expected);
}

void expect_id(const StoreResult<PersistentId>& result, std::uint64_t expected)
{
    ASSERT_TRUE(result) << "Failed with StoreError " << static_cast<int>(*result.error());
    EXPECT_EQ(result.value()->value(), expected);
}

TEST_F(PlayerIdCounterRecord, IsTheGamesFileAndRange)
{
    EXPECT_EQ(PlayerIdCounter::RECORD_PATH, "misc/highest_player_id");
    EXPECT_EQ(HIGHEST_PLAYER_ID, LIMIT);
}

// highest()

TEST_F(PlayerIdCounterRecord, HighestReadsOneNumberWithAsciiWhitespaceAroundIt)
{
    const std::vector<std::pair<std::string, std::uint64_t>> valid_records {
        { "1", 1 }, { "1\n", 1 }, { "41", 41 }, { "41\r\n", 41 },
        { " \t\r\n\v\f41\f\v\n\r\t ", 41 }, { "2147483645\n", LIMIT - 1 },
        { "2147483646", LIMIT }, { "2147483646\n", LIMIT },
        // Leading zeros change nothing: neither octal, nor too long a number.
        { "01", 1 }, { "007", 7 }, { " 010\n", 10 }, { "0000000000000000000000000002147483646\n", LIMIT }
    };
    AtomicFileStore store(root, *this);
    const PlayerIdCounter counter(store);
    for (const std::pair<std::string, std::uint64_t>& record : valid_records) {
        SCOPED_TRACE(testing::PrintToString(record.first));
        ASSERT_NO_FATAL_FAILURE(write_record(record.first));
        expect_id(counter.highest(), record.second);
        expect_only_record(record.first);
    }
}

TEST_F(PlayerIdCounterRecord, HighestIsNotFoundWithoutARecord)
{
    AtomicFileStore store(root, *this);
    const PlayerIdCounter counter(store);
    expect_error(counter.highest(), StoreError::NOT_FOUND);
    EXPECT_FALSE(present(RECORD_FOLDER));

    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / RECORD_FOLDER, error)) << error.message();
    expect_error(counter.highest(), StoreError::NOT_FOUND);
}

TEST_F(PlayerIdCounterRecord, HighestRefusesAnythingElseInTheFile)
{
    AtomicFileStore store(root, *this);
    const PlayerIdCounter counter(store);
    for (const std::string& damaged : damaged_records()) {
        SCOPED_TRACE(testing::PrintToString(damaged));
        ASSERT_NO_FATAL_FAILURE(write_record(damaged));
        expect_error(counter.highest(), StoreError::CORRUPT_DATA);
        expect_only_record(damaged);
    }
}

// allocate()

TEST_F(PlayerIdCounterRecord, AllocateRecordsEachIdInDecimalWithOneNewline)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record(" 8\r\n"));
    expect_id(counter.allocate(), 9);
    expect_only_record("9\n");
    expect_id(counter.allocate(), 10);
    expect_only_record("10\n");
    expect_id(counter.highest(), 10);
    EXPECT_EQ(warnings, 0) << diagnostic;
}

TEST_F(PlayerIdCounterRecord, AllocateGivesTwoAfterTheLowestRecord)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record("1\n"));
    expect_id(counter.allocate(), 2);
    expect_only_record("2\n");
}

TEST_F(PlayerIdCounterRecord, LeadingZerosAreReadButNotWritten)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record("007"));
    ASSERT_TRUE(counter.raise_to(PersistentId { 7u }));
    expect_only_record("007");
    expect_id(counter.allocate(), 8);
    expect_only_record("8\n");
}

TEST_F(PlayerIdCounterRecord, AllocateContinuesAfterARestart)
{
    ASSERT_NO_FATAL_FAILURE(write_record("900\n"));
    for (const std::uint64_t expected : { 901, 902, 903 }) {
        AtomicFileStore store(root, *this);
        PlayerIdCounter counter(store);
        expect_id(counter.allocate(), expected);
    }
    expect_only_record("903\n");
}

// A counter that remembers the record between calls would give the same ID as the other one.
TEST_F(PlayerIdCounterRecord, AllocateNeverRepeatsAnIdFromAnotherCounterOnTheSameFolder)
{
    ASSERT_NO_FATAL_FAILURE(write_record("900\n"));
    AtomicFileStore first_store(root, *this);
    AtomicFileStore second_store(root, *this);
    PlayerIdCounter first(first_store);
    PlayerIdCounter second(second_store);
    expect_id(first.allocate(), 901);
    expect_id(second.allocate(), 902);
    expect_id(first.allocate(), 903);
    expect_id(second.highest(), 903);
}

TEST_F(PlayerIdCounterRecord, AllocateFailsWithoutARecordAndWritesNothing)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_error(counter.allocate(), StoreError::NOT_FOUND);
    EXPECT_FALSE(present(RECORD_FOLDER));
}

TEST_F(PlayerIdCounterRecord, AllocateRefusesADamagedRecordAndLeavesItAlone)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    for (const std::string& damaged : damaged_records()) {
        SCOPED_TRACE(testing::PrintToString(damaged));
        ASSERT_NO_FATAL_FAILURE(write_record(damaged));
        expect_error(counter.allocate(), StoreError::CORRUPT_DATA);
        expect_only_record(damaged);
    }
}

TEST_F(PlayerIdCounterRecord, AllocateGivesOutTheLimitAndThenNoMore)
{
    ASSERT_NO_FATAL_FAILURE(write_record("2147483645\n"));
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_id(counter.allocate(), LIMIT);
    expect_only_record("2147483646\n");
    expect_error(counter.allocate(), StoreError::CONFLICT);

    // Without its newline, a record that was written again would differ.
    ASSERT_NO_FATAL_FAILURE(write_record("2147483646"));
    AtomicFileStore reopened(root, *this);
    PlayerIdCounter restarted(reopened);
    expect_error(restarted.allocate(), StoreError::CONFLICT);
    expect_only_record("2147483646");
    expect_id(restarted.highest(), LIMIT);
}

// raise_to()

TEST_F(PlayerIdCounterRecord, RaiseToCreatesTheRecordAndItsFolder)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_TRUE(counter.raise_to(PersistentId { 65432u }));
    expect_only_record("65432\n");
    EXPECT_EQ(warnings, 0) << "A missing record is not a damaged one: " << diagnostic;
    expect_id(counter.allocate(), 65433);
}

// ID 1 has a special right in one staff command, so no new character may get it.
TEST_F(PlayerIdCounterRecord, RaiseToZeroOrOneCreatesARecordOfOne)
{
    for (const std::uint64_t player_id : { 0, 1 }) {
        SCOPED_TRACE(player_id);
        AtomicFileStore store(root, *this);
        PlayerIdCounter counter(store);
        ASSERT_TRUE(counter.raise_to(PersistentId { player_id }));
        expect_only_record("1\n");
        EXPECT_EQ(warnings, 0) << diagnostic;
        expect_id(counter.allocate(), 2);
        std::error_code error;
        disk::remove_all(root / RECORD_FOLDER, error);
        ASSERT_FALSE(error) << error.message();
    }

    // The lowest record is already high enough.
    ASSERT_NO_FATAL_FAILURE(write_record("1"));
    AtomicFileStore store(root, *this);
    ASSERT_TRUE(PlayerIdCounter(store).raise_to(PersistentId { 0u }));
    expect_only_record("1");
}

TEST_F(PlayerIdCounterRecord, RaiseToMovesTheRecordUpToTheLimit)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record("41\n"));
    ASSERT_TRUE(counter.raise_to(PersistentId { 42u }));
    expect_only_record("42\n");
    ASSERT_TRUE(counter.raise_to(PersistentId { LIMIT }));
    expect_only_record("2147483646\n");
    EXPECT_EQ(warnings, 0) << diagnostic;
}

// The spaces show whether the record was written again.
TEST_F(PlayerIdCounterRecord, RaiseToLeavesTheBytesOfAHighEnoughRecordAlone)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record(" 41 "));
    for (const std::uint64_t player_id : { 0, 1, 40, 41 }) {
        SCOPED_TRACE(player_id);
        EXPECT_TRUE(counter.raise_to(PersistentId { player_id }));
        expect_only_record(" 41 ");
    }
    EXPECT_EQ(warnings, 0) << diagnostic;
}

TEST_F(PlayerIdCounterRecord, RaiseToReplacesADamagedRecordWithOneWarning)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    for (const std::string& damaged : damaged_records()) {
        SCOPED_TRACE(testing::PrintToString(damaged));
        ASSERT_NO_FATAL_FAILURE(write_record(damaged));
        warnings = 0;
        ASSERT_TRUE(counter.raise_to(PersistentId { 7u }));
        expect_only_record("7\n");
        EXPECT_EQ(warnings, 1) << diagnostic;
    }

    warnings = 0;
    ASSERT_TRUE(counter.raise_to(PersistentId { 8u }));
    EXPECT_EQ(warnings, 0) << "The record is no longer damaged";
}

TEST_F(PlayerIdCounterRecord, RaiseToZeroReplacesADamagedRecordWithOneWarning)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    for (const std::string& damaged : damaged_records()) {
        SCOPED_TRACE(testing::PrintToString(damaged));
        ASSERT_NO_FATAL_FAILURE(write_record(damaged));
        warnings = 0;
        ASSERT_TRUE(counter.raise_to(PersistentId { 0u }));
        expect_only_record("1\n");
        EXPECT_EQ(warnings, 1) << diagnostic;
    }
}

TEST_F(PlayerIdCounterRecord, ADamagedRecordThatIsNotReplacedGivesNoWarning)
{
    ASSERT_NO_FATAL_FAILURE(write_record("damaged"));
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_error(counter.raise_to(PersistentId { LIMIT + 1 }), StoreError::CONFLICT);
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    expect_error(counter.raise_to(PersistentId { 7u }), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(warnings, 0) << diagnostic;
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "damaged");

    ASSERT_TRUE(store.release_empty_reservation(PlayerIdCounter::RECORD_PATH));
    ASSERT_TRUE(counter.raise_to(PersistentId { 7u }));
    expect_only_record("7\n");
    EXPECT_EQ(warnings, 1) << diagnostic;
}

TEST_F(PlayerIdCounterRecord, TheWarningGivesNoIdOrOtherContents)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_NO_FATAL_FAILURE(write_record("Ada ann.smith@example.com 55667788"));
    ASSERT_TRUE(counter.raise_to(PersistentId { 99887766u }));
    EXPECT_EQ(warnings, 1);
    for (const std::string_view secret : { "Ada", "ann.smith", "example.com", "55667788", "99887766" }) {
        EXPECT_EQ(diagnostic.find(secret), std::string::npos) << diagnostic;
    }
}

TEST_F(PlayerIdCounterRecord, RaiseToRefusesAnIdAboveTheLimitAndWritesNothing)
{
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    for (const std::uint64_t player_id : TOO_HIGH) {
        SCOPED_TRACE(player_id);
        expect_error(counter.raise_to(PersistentId { player_id }), StoreError::CONFLICT);
        EXPECT_FALSE(present(RECORD_FOLDER));
    }

    for (const std::string text : { "41", "2147483646", "damaged" }) {
        SCOPED_TRACE(text);
        ASSERT_NO_FATAL_FAILURE(write_record(text));
        for (const std::uint64_t player_id : TOO_HIGH) {
            SCOPED_TRACE(player_id);
            expect_error(counter.raise_to(PersistentId { player_id }), StoreError::CONFLICT);
            expect_only_record(text);
        }
    }
}

TEST_F(PlayerIdCounterRecord, NoFailureLogsAnId)
{
    ASSERT_NO_FATAL_FAILURE(write_record("55667788"));
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_error(counter.allocate(), StoreError::RECOVERY_REQUIRED);
    expect_error(counter.raise_to(PersistentId { 99887766u }), StoreError::RECOVERY_REQUIRED);
    expect_error(counter.raise_to(PersistentId { 4455667788u }), StoreError::CONFLICT);
    ASSERT_NO_FATAL_FAILURE(write_record("55667788 x"));
    expect_error(counter.highest(), StoreError::CORRUPT_DATA);
    for (const std::string_view player_id : { "5566778", "9988776" }) {
        EXPECT_EQ(diagnostic.find(player_id), std::string::npos) << diagnostic;
    }
}

// A folder in the record's place cannot be read as a file, on any host.
TEST_F(PlayerIdCounterRecord, ARecordThatCannotBeReadIsNeitherMissingNorReplaced)
{
    const disk::path inside = disk::path(PlayerIdCounter::RECORD_PATH) / "kept";
    std::error_code error;
    disk::create_directories(root / PlayerIdCounter::RECORD_PATH, error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream(root / inside, std::ios::binary) << "kept";
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    const StoreResult<PersistentId> highest = counter.highest();
    ASSERT_FALSE(highest);
    EXPECT_NE(*highest.error(), StoreError::NOT_FOUND) << "Something is there";
    EXPECT_FALSE(counter.allocate());
    for (const std::uint64_t player_id : { 0, 1, 42 }) {
        EXPECT_FALSE(counter.raise_to(PersistentId { player_id })) << player_id;
    }
    EXPECT_EQ(warnings, 0) << diagnostic;
    EXPECT_EQ(bytes(inside), "kept");
    const disk::directory_iterator entries(root / RECORD_FOLDER, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(std::distance(disk::begin(entries), disk::end(entries)), 1) << "The attempts left other files behind";
}

// The server may have created the record for its group too.
TEST_F(PlayerIdCounterRecord, AReplacedRecordKeepsItsPermissionsAndANewOneIsPrivate)
{
    using Mode = disk::perms;
    constexpr Mode PRIVATE = Mode::owner_read | Mode::owner_write;
    const disk::path record = root / PlayerIdCounter::RECORD_PATH;
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    std::error_code error;
    for (const Mode mode : { PRIVATE | Mode::group_read, PRIVATE | Mode::group_read | Mode::others_read,
             PRIVATE | Mode::group_read | Mode::group_write }) {
        SCOPED_TRACE(static_cast<int>(mode));
        for (const std::string text : { "41\n", "damaged" }) {
            SCOPED_TRACE(text);
            ASSERT_NO_FATAL_FAILURE(write_record(text));
            disk::permissions(record, mode, error);
            ASSERT_FALSE(error) << error.message();
            if (disk::status(record, error).permissions() != mode) {
                GTEST_SKIP() << "This host does not keep such permissions";
            }
            ASSERT_TRUE(counter.raise_to(PersistentId { 50u }));
            EXPECT_EQ(disk::status(record, error).permissions(), mode) << "after raise_to()";
            expect_id(counter.allocate(), 51);
            EXPECT_EQ(disk::status(record, error).permissions(), mode) << "after allocate()";
        }
    }

    ASSERT_TRUE(disk::remove(record, error)) << error.message();
    ASSERT_TRUE(counter.raise_to(PersistentId { 50u }));
    EXPECT_EQ(disk::status(record, error).permissions(), PRIVATE);
}

// Unfinished writes

TEST_F(PlayerIdCounterRecord, AnUnfinishedWriteStopsOnlyWhatHasToWriteUntilItIsReleased)
{
    ASSERT_NO_FATAL_FAILURE(write_record("41"));
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_id(counter.highest(), 41);
    expect_error(counter.allocate(), StoreError::RECOVERY_REQUIRED);
    expect_error(counter.raise_to(PersistentId { 42u }), StoreError::RECOVERY_REQUIRED);
    EXPECT_TRUE(counter.raise_to(PersistentId { 41u })) << "The record is already high enough";
    EXPECT_TRUE(counter.raise_to(PersistentId { 7u })) << "The record is already high enough";
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "41");
    EXPECT_TRUE(present(UNFINISHED_WRITE)) << "Only an operator may release it";

    ASSERT_TRUE(store.release_empty_reservation(PlayerIdCounter::RECORD_PATH));
    expect_id(counter.allocate(), 42);
    EXPECT_TRUE(counter.raise_to(PersistentId { 50u }));
    expect_only_record("50\n");
}

TEST_F(PlayerIdCounterRecord, AnUnfinishedWriteWithFilesInItIsKeptForRecovery)
{
    ASSERT_NO_FATAL_FAILURE(write_record("41\n"));
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    const disk::path prepared = disk::path(UNFINISHED_WRITE) / "new";
    const disk::path backup = disk::path(UNFINISHED_WRITE) / "old";
    std::ofstream(root / prepared, std::ios::binary) << "4";
    std::ofstream(root / backup, std::ios::binary) << "41\n";
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_id(counter.highest(), 41);
    expect_error(counter.allocate(), StoreError::RECOVERY_REQUIRED);
    expect_error(counter.raise_to(PersistentId { 42u }), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "41\n");
    EXPECT_EQ(bytes(prepared), "4");
    EXPECT_EQ(bytes(backup), "41\n");
}

TEST_F(PlayerIdCounterRecord, AnUnfinishedWriteAlsoStopsRaiseToFromCreatingOrReplacingARecord)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / RECORD_FOLDER, error)) << error.message();
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_error(counter.raise_to(PersistentId { 42u }), StoreError::RECOVERY_REQUIRED);
    EXPECT_FALSE(present(PlayerIdCounter::RECORD_PATH));

    ASSERT_NO_FATAL_FAILURE(write_record("damaged"));
    expect_error(counter.raise_to(PersistentId { 42u }), StoreError::RECOVERY_REQUIRED);
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "damaged");
}

TEST_F(PlayerIdCounterRecord, ARecordsOwnProblemIsReportedBeforeAnUnfinishedWrite)
{
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / RECORD_FOLDER, error)) << error.message();
    ASSERT_NO_FATAL_FAILURE(leave_unfinished_write());
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_error(counter.highest(), StoreError::NOT_FOUND);
    expect_error(counter.allocate(), StoreError::NOT_FOUND);
    EXPECT_FALSE(present(PlayerIdCounter::RECORD_PATH));

    ASSERT_NO_FATAL_FAILURE(write_record("damaged"));
    expect_error(counter.highest(), StoreError::CORRUPT_DATA);
    expect_error(counter.allocate(), StoreError::CORRUPT_DATA);
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "damaged");

    ASSERT_NO_FATAL_FAILURE(write_record("2147483646"));
    expect_id(counter.highest(), LIMIT);
    expect_error(counter.allocate(), StoreError::CONFLICT);
    EXPECT_EQ(bytes(PlayerIdCounter::RECORD_PATH), "2147483646");
    EXPECT_TRUE(present(UNFINISHED_WRITE)) << "Only an operator may release it";
}

TEST_F(PlayerIdCounterRecord, AnotherFilesUnfinishedWriteDoesNotStopTheCounter)
{
    ASSERT_NO_FATAL_FAILURE(write_record("41\n"));
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "misc/.rots-txn-ban_list", error)) << error.message();
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    expect_id(counter.allocate(), 42);
    EXPECT_TRUE(counter.raise_to(PersistentId { 50u }));
    expect_id(counter.highest(), 50);
}
} // namespace
