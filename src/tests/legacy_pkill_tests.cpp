#include "../db.h"
#include "../pkill.h"
#include "../utils.h"
#include "operational_test_root.h"
#include "rots/staff_codecs/kill_codec.h"
#include "scoped_global.h"
#include "world_fixture.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

extern player_index_element* player_table;
extern int top_of_p_table;
extern descriptor_data* descriptor_list;
extern PKILL* pkill_tab;
extern int pkill_tab_len;
extern void* create_pointer;
extern char_data* combat_list;
int pkill_read_file(const char* file);
int pkill_update_player_tab(PKILL records[], int count);
long pkill_update_character_by_id(long idnum, int points);
int pkill_update_file(const char* file, PKILL records[], int count);
void pkill_delete_file(const char* file);

namespace {

using rots_tests::ScopedGlobal;
using namespace std::string_literals;
using rots::domain_ids::PersistentId;
using rots::persistence_dto::PkillRecord;
namespace codec = rots::staff_codecs;

constexpr int DAY = 86400;
constexpr char HISTORY[] = "misc/pklist";

// Only the clock-dependent prefix varies. The remaining 20 bytes are literal file fields.
std::string timestamp(std::time_t seconds)
{
    const auto value = static_cast<std::uint32_t>(seconds);
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<char>((value >> shift) & 0xff));
    }
    return bytes;
}

std::string history_bytes()
{
    std::ifstream input(HISTORY, std::ios::binary);
    EXPECT_TRUE(input);
    const std::istreambuf_iterator<char> first(input);
    const std::istreambuf_iterator<char> last;
    return { first, last };
}

void check_history(const std::string& expected)
{
    std::error_code error;
    std::filesystem::directory_iterator entry("misc", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NE(entry, std::filesystem::directory_iterator { });
    EXPECT_EQ(entry->path().filename(), "pklist");
    entry.increment(error);
    EXPECT_FALSE(error) << error.message();
    EXPECT_EQ(entry, std::filesystem::directory_iterator { });

    const std::string bytes = history_bytes();
    ASSERT_EQ(bytes, expected);
}

void seed_history(const std::string& bytes)
{
    std::ofstream output(HISTORY, std::ios::binary);
    output << bytes;
    output.close();
    ASSERT_TRUE(output);
    check_history(bytes);
}

// Check the category and message on the same line, skipping the variable log timestamp.
void expect_log(std::string_view messages, int category, const std::string& message)
{
    const std::size_t position = messages.find(" :: " + message + "\n");
    ASSERT_NE(position, std::string_view::npos) << messages;
    const std::size_t previous = messages.rfind('\n', position);
    std::size_t start = 0;
    if (previous != std::string_view::npos) {
        start = previous + 1;
    }
    EXPECT_EQ(messages.substr(start, 3), std::to_string(category) + ", ") << messages;
}

// Each log line as "category, message", without its timestamp.
std::vector<std::string> logged_lines(const std::string& messages)
{
    constexpr std::string_view CATEGORY_END = ", ";
    constexpr std::string_view TIMESTAMP_END = " :: ";
    std::vector<std::string> lines;
    std::istringstream input(messages);
    std::string line;
    while (std::getline(input, line)) {
        const std::size_t category_end = line.find(CATEGORY_END);
        const std::size_t timestamp_end = line.find(TIMESTAMP_END);
        if (category_end < timestamp_end && timestamp_end != std::string::npos) {
            const std::size_t timestamp_start = category_end + CATEGORY_END.size();
            const std::size_t message_start = timestamp_end + TIMESTAMP_END.size();
            line.erase(timestamp_start, message_start - timestamp_start);
        }
        lines.push_back(line);
    }
    return lines;
}

// Own the synthetic player index and kill history until the check returns, including in a child.
class ScopedKillHistory {
public:
    // Enter the private directory before calling the file readers or writers.
    void prepare()
    {
        players[0].idnum = 513;
        players[0].race = RACE_HUMAN;
        players[1].idnum = 42;
        players[1].race = RACE_ORC;
        for (std::size_t index = 0; index < players.size(); ++index) {
            players[index].name = names[index].data();
            players[index].rank = PKILL_UNRANKED;
            players[index].totalrank = PKILL_UNRANKED;
        }
        ASSERT_TRUE(sandbox.enter());
        std::error_code error;
        ASSERT_TRUE(std::filesystem::is_empty("misc", error)) << error.message();
    }

    // The first boot awards points to these two known IDs. Undo them before replaying survivors.
    void reset_for_reboot()
    {
        for (int index = 0; index <= top_of_p_table; ++index) {
            player_index_element& player = players[index];
            pkill_unref_character_by_index(index);
            const long updated = pkill_update_character_by_id(player.idnum, -player.warpoints);
            ASSERT_EQ(updated, index);
            ASSERT_EQ(player.warpoints, 0);
            player.rank = PKILL_UNRANKED;
            player.totalrank = PKILL_UNRANKED;
        }
        std::free(pkill_tab);
        pkill_tab = nullptr;
        pkill_tab_len = 0;
        ASSERT_EQ(pkill_get_good_fame(), 0);
        ASSERT_EQ(pkill_get_evil_fame(), 0);
    }

    ~ScopedKillHistory()
    {
        std::free(pkill_tab);
    }

private:
    OperationalTestRoot sandbox; // Owns the temporary misc directory.
    std::array<player_index_element, 2> players { }; // IDs deliberately out of table order.
    std::array<std::string, 2> names { "reed", "ash" }; // Cleared IDs trigger name lookup.
    ScopedGlobal<player_index_element*> table { player_table, players.data() }; // Borrow fixture entries.
    ScopedGlobal<int> last_player { top_of_p_table, 1 }; // Limit lookup to the fixture.
    ScopedGlobal<descriptor_data*> descriptors { descriptor_list, nullptr }; // Keep logs off game connections.
    ScopedGlobal<PKILL*> records { pkill_tab, nullptr }; // Preserve pre-existing history.
    ScopedGlobal<int> count { pkill_tab_len, 0 }; // Start with no records.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restore the CREATE scratch pointer.
};

TEST(LegacyPkill, DistinguishesMissingHistoryFromAnEmptyFile)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    testing::internal::CaptureStderr();
    const int missing = pkill_read_file(HISTORY);
    const std::string diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_EQ(missing, 0);
    EXPECT_EQ(pkill_get_total(), 0);
    expect_log(diagnostic, 1, "read_pkill_file: pkill file 'misc/pklist' does not exist.");
    std::error_code error;
    EXPECT_TRUE(std::filesystem::is_empty("misc", error)) << error.message();

    ASSERT_NO_FATAL_FAILURE(seed_history(""));
    testing::internal::CaptureStderr();
    const int empty = pkill_read_file(HISTORY);
    EXPECT_TRUE(testing::internal::GetCapturedStderr().empty());
    EXPECT_EQ(empty, 0);
    EXPECT_EQ(pkill_get_total(), 0);
    check_history("");
}

TEST(LegacyPkill, ImportsExpiredHistoryWithUnsignedLevelsAndIgnoresAShortTail)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    const std::string bytes = "\xfe\xff\xff\xff\x01\x02\x00\x00\x2a\x00\x00\x00"
                       "\xfe\x81\x35\xac\x04\x03\x02\x01\xf9\xff\xff\xff"
                       "\x00\x80\x90"s;
    ASSERT_NO_FATAL_FAILURE(seed_history(bytes));
    ASSERT_EQ(pkill_read_file(HISTORY), 1);
    ASSERT_EQ(pkill_get_total(), 1);
    ASSERT_NE(pkill_tab, nullptr);
    EXPECT_EQ(pkill_tab[0].kill_time, -2);
    EXPECT_EQ(pkill_tab[0].killer, 513);
    EXPECT_EQ(pkill_tab[0].victim, 42);
    EXPECT_EQ(pkill_tab[0].killer_level, 254);
    EXPECT_EQ(pkill_tab[0].victim_level, 129);
    EXPECT_EQ(pkill_tab[0].killer_points, 0x01020304);
    EXPECT_EQ(pkill_tab[0].victim_points, -7);
    check_history(bytes);
}

TEST(LegacyPkill, ReportsFailedAppendAndTruncateWithoutChangingTheBlockingFile)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    ASSERT_NO_FATAL_FAILURE(seed_history("blocker"));
    constexpr char BLOCKED[] = "misc/pklist/child";
    PKILL record { static_cast<int>(std::time(nullptr)), 0, 1, 10, 20, 21, -7 };
    testing::internal::CaptureStderr();
    const int written = pkill_update_file(BLOCKED, &record, 1);
    const std::string append = testing::internal::GetCapturedStderr();
    EXPECT_EQ(written, 0);
    expect_log(append, 1, "Failed to open pkill file misc/pklist/child.");
    check_history("blocker");

    testing::internal::CaptureStderr();
    pkill_delete_file(BLOCKED);
    const std::string truncate = testing::internal::GetCapturedStderr();
    expect_log(truncate, 1, "Could not delete pkill file 'misc/pklist/child'.");
    check_history("blocker");
}

TEST(LegacyPkill, WritesRowsTheImporterDecodesFieldForField)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    const int now = static_cast<int>(std::time(nullptr));
    // In memory a record names its players by position in the index, which holds IDs 513 and 42.
    std::array<PKILL, 2> records { {
        { now - 1, 0, 1, 200, 250, 0x01020304, -7 },
        { now, 1, 0, 30, 28, 5, -0x01020304 },
    } };
    const int record_count = static_cast<int>(records.size());
    testing::internal::CaptureStderr();
    const int written = pkill_update_file(HISTORY, records.data(), record_count);
    testing::internal::GetCapturedStderr();
    ASSERT_EQ(written, record_count);

    const std::string bytes = history_bytes();
    codec::DecodeIssues issues;
    const codec::Result<codec::KillRecords> decoded = codec::decode_legacy_kills(bytes, &issues);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(issues.kills_without_player_killer, 0u);
    EXPECT_EQ(issues.kills_without_victim, 0u);
    const std::vector<PkillRecord>& kills = decoded.value()->entries;
    ASSERT_EQ(kills.size(), records.size());
    for (std::size_t index = 0; index < records.size(); ++index) {
        SCOPED_TRACE(index);
        const PKILL& expected = records[index];
        const PkillRecord& kill = kills[index];
        const auto killer_id = static_cast<std::uint64_t>(player_table[expected.killer].idnum);
        const auto victim_id = static_cast<std::uint64_t>(player_table[expected.victim].idnum);
        EXPECT_EQ(kill.killer, PersistentId { killer_id });
        EXPECT_EQ(kill.victim, PersistentId { victim_id });
        EXPECT_EQ(kill.occurred_at, expected.kill_time);
        EXPECT_EQ(kill.killer_level, expected.killer_level);
        EXPECT_EQ(kill.victim_level, expected.victim_level);
        EXPECT_EQ(kill.killer_points, expected.killer_points);
        EXPECT_EQ(kill.victim_points, expected.victim_points);
    }
}

// Let the server record a player's death at the hands of an orc follower whose leader is not
// fighting, then decode the row it saved.
void check_follower_kill()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    constexpr int FOLLOWER_LEVEL = 12;
    constexpr int VICTIM_LEVEL = 30;
    // pkill_weight: victim level * 1000 / (total attacker levels squared), rounded down.
    constexpr int WEIGHT = VICTIM_LEVEL * 1000 / (FOLLOWER_LEVEL * FOLLOWER_LEVEL);
    constexpr int POINTS = FOLLOWER_LEVEL * WEIGHT;
    char victim_name[] = "reed";
    char leader_name[] = "ash";
    char follower_name[] = "a war orc";
    char_data victim { };
    victim.player.name = victim_name;
    victim.player.race = RACE_HUMAN;
    victim.player.level = VICTIM_LEVEL;
    victim.specials2.idnum = player_table[0].idnum;
    char_data leader { };
    leader.player.name = leader_name;
    leader.player.race = RACE_ORC;
    char_data follower { };
    follower.player.short_descr = follower_name;
    follower.player.race = RACE_ORC;
    follower.player.level = FOLLOWER_LEVEL;
    follower.specials2.act = MOB_ISNPC | MOB_ORC_FRIEND | MOB_PET;
    follower.specials.affected_by = AFF_CHARM;
    follower.master = &leader;
    follower.specials.fighting = &victim;
    const ScopedGlobal<char_data*> fighters { combat_list, &follower };

    const std::time_t before = std::time(nullptr);
    testing::internal::CaptureStderr();
    pkill_create(&victim);
    testing::internal::GetCapturedStderr();
    const std::time_t after = std::time(nullptr);
    EXPECT_EQ(player_table[0].warpoints, -POINTS);

    const std::string bytes = history_bytes();
    codec::DecodeIssues issues;
    const codec::Result<codec::KillRecords> decoded = codec::decode_legacy_kills(bytes, &issues);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(issues.kills_without_player_killer, 1u);
    ASSERT_EQ(decoded.value()->entries.size(), 1u);
    const PkillRecord& kill = decoded.value()->entries.front();
    EXPECT_FALSE(kill.killer);
    EXPECT_EQ(kill.victim, PersistentId { 513u });
    EXPECT_GE(kill.occurred_at, before);
    EXPECT_LE(kill.occurred_at, after);
    EXPECT_EQ(kill.killer_level, FOLLOWER_LEVEL);
    EXPECT_EQ(kill.victim_level, VICTIM_LEVEL);
    EXPECT_EQ(kill.killer_points, POINTS);
    EXPECT_EQ(kill.victim_points, -POINTS);
}

// Boot from rows with ID 0 for the killer, the victim and both, then decode the history the server
// rewrites.
void check_lost_player_ids()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    const std::time_t now = std::time(nullptr);
    const std::string prefix = timestamp(now);
    // Every row has killer level 12, victim level 30, and 480 points won and lost.
    const std::string details = "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"s;
    const std::string no_killer = prefix + "\x00\x00\x00\x00\x01\x02\x00\x00"s + details;
    const std::string no_victim = prefix + "\x2a\x00\x00\x00\x00\x00\x00\x00"s + details;
    const std::string no_player = prefix + "\x00\x00\x00\x00\x00\x00\x00\x00"s + details;
    const std::string input = no_killer + no_victim + no_player;
    ASSERT_NO_FATAL_FAILURE(seed_history(input));
    testing::internal::CaptureStderr();
    boot_pkills();
    testing::internal::GetCapturedStderr();
    EXPECT_EQ(player_table[0].warpoints, -480);
    EXPECT_EQ(player_table[1].warpoints, 480);
    ASSERT_NO_FATAL_FAILURE(check_history(input));

    const std::string bytes = history_bytes();
    codec::DecodeIssues issues;
    const codec::Result<codec::KillRecords> decoded = codec::decode_legacy_kills(bytes, &issues);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(issues.kills_without_player_killer, 2u);
    EXPECT_EQ(issues.kills_without_victim, 2u);
    const std::vector<PkillRecord>& kills = decoded.value()->entries;
    ASSERT_EQ(kills.size(), 3u);
    EXPECT_FALSE(kills[0].killer);
    EXPECT_EQ(kills[0].victim, PersistentId { 513u });
    EXPECT_EQ(kills[1].killer, PersistentId { 42u });
    EXPECT_FALSE(kills[1].victim);
    EXPECT_FALSE(kills[2].killer);
    EXPECT_FALSE(kills[2].victim);
    for (const PkillRecord& kill : kills) {
        EXPECT_EQ(kill.occurred_at, now);
        EXPECT_EQ(kill.killer_level, 12);
        EXPECT_EQ(kill.victim_level, 30);
        EXPECT_EQ(kill.killer_points, 480);
        EXPECT_EQ(kill.victim_points, -480);
    }
}

// A player from the fixture's index, ready to kill or be killed.
struct IndexedPlayer {
    IndexedPlayer(int player_index, int level)
    {
        const player_index_element& entry = player_table[player_index];
        character.player.name = entry.name;
        character.player.race = entry.race;
        character.player.level = level;
        character.specials2.idnum = entry.idnum;
    }

    char_data character { }; // Borrows its name from the index.
};

// Let killer defeat victim, and return what the server logged.
std::vector<std::string> log_of_kill(IndexedPlayer& killer, IndexedPlayer& victim)
{
    const ScopedGlobal<char_data*> target { killer.character.specials.fighting, &victim.character };
    const ScopedGlobal<char_data*> fighters { combat_list, &killer.character };
    testing::internal::CaptureStderr();
    pkill_create(&victim.character);
    const std::string messages = testing::internal::GetCapturedStderr();
    return logged_lines(messages);
}

// Let two players kill each other in turn, and check the file after each kill.
void check_two_kills()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    IndexedPlayer reed(0, 30);
    IndexedPlayer ash(1, 20);

    const std::vector<std::string> first_log = log_of_kill(ash, reed);
    const std::vector<std::string> expected_first_log {
        "4, Creating pkill: ash killed reed.",
        "4, Check expiration: killer 1, victim 0, days elapsed 0.",
    };
    EXPECT_EQ(first_log, expected_first_log);
    ASSERT_EQ(pkill_get_total(), 1);
    // The weight is 30 * 1000 / (20 * 20) = 75, so the kill is worth 1500 points.
    const std::string first_row = timestamp(pkill_tab[0].kill_time)
        + "\x2a\x00\x00\x00\x01\x02\x00\x00\x14\x1e\x00\x00\xdc\x05\x00\x00\x24\xfa\xff\xff"s;
    ASSERT_NO_FATAL_FAILURE(check_history(first_row));

    const std::vector<std::string> second_log = log_of_kill(reed, ash);
    const std::vector<std::string> expected_second_log {
        "4, Creating pkill: reed killed ash.",
        "4, Check expiration: killer 0, victim 1, days elapsed 0.",
    };
    EXPECT_EQ(second_log, expected_second_log) << "Only the new kill is considered";
    ASSERT_EQ(pkill_get_total(), 2);
    // The weight is 20 * 1000 / (30 * 30) = 22, so the kill is worth 660 points.
    const std::string second_row = timestamp(pkill_tab[1].kill_time)
        + "\x01\x02\x00\x00\x2a\x00\x00\x00\x1e\x14\x00\x00\x94\x02\x00\x00\x6c\xfd\xff\xff"s;
    check_history(first_row + second_row);
    EXPECT_EQ(player_table[0].warpoints, 660 - 1500);
    EXPECT_EQ(player_table[1].warpoints, 1500 - 660);
}

// Let a player kill a level 1 enemy, and check that the kill counts but is not saved.
void check_kill_that_expires_at_once(int killer_level, int expected_points)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    IndexedPlayer victim(0, 1);
    IndexedPlayer killer(1, killer_level);

    const std::vector<std::string> log = log_of_kill(killer, victim);
    const std::vector<std::string> expected_log {
        "4, Creating pkill: ash killed reed.",
        "4, Check expiration: killer 1, victim 0, days elapsed 0.",
    };
    EXPECT_EQ(log, expected_log);
    ASSERT_EQ(pkill_get_total(), 1);
    EXPECT_EQ(pkill_tab[0].killer, 1);
    EXPECT_EQ(pkill_tab[0].victim, 0);
    EXPECT_EQ(pkill_tab[0].killer_level, killer_level);
    EXPECT_EQ(pkill_tab[0].victim_level, 1);
    EXPECT_EQ(pkill_tab[0].killer_points, expected_points);
    EXPECT_EQ(pkill_tab[0].victim_points, -expected_points);
    EXPECT_EQ(player_table[0].warpoints, -expected_points);
    EXPECT_EQ(player_table[1].warpoints, expected_points);
    EXPECT_EQ(player_table[1].rank, 0) << "The killer joins the ranking";
    check_history("");
}

// The points round down to zero here: 1 * 1000 / (40 * 40).
void check_level_40_killing_level_1()
{
    check_kill_that_expires_at_once(40, 0);
}

// The lowest killer level whose kill of a level 1 expires at once, and which still scores.
void check_level_31_killing_level_1()
{
    check_kill_that_expires_at_once(31, 31);
}

// Boot from a current, an unusable and an expired row, and check the whole log.
void check_boot_log_order()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    // The middle of a day keeps the number of elapsed days steady while the test runs.
    const std::time_t today = std::time(nullptr) - DAY / 2;
    const std::string current = timestamp(today) + "\x01\x02\x00\x00\x2a\x00\x00\x00"
                                                   "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"s;
    // The killer's ID is too large to keep as a reference.
    const std::string unusable = timestamp(today) + "\xfe\xff\xff\x7f\x2a\x00\x00\x00"
                                                    "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"s;
    // A level 0 killer's row lasts one day.
    const std::string expired = timestamp(today - DAY) + "\x2a\x00\x00\x00\x01\x02\x00\x00"
                                                         "\x00\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"s;
    ASSERT_NO_FATAL_FAILURE(seed_history(current + unusable + expired));
    testing::internal::CaptureStderr();
    boot_pkills();
    const std::string messages = testing::internal::GetCapturedStderr();
    const std::vector<std::string> expected {
        "1, Pkills read: 3",
        "1, Updated player table with 3 pkills from file.",
        "1, Pkill file deleted.",
        "4, Check expiration: killer 0, victim 1, days elapsed 0.",
        "1, SYSERR: pkill_update_file: dropping a pkill record with no idnum to write "
        "(killer reference -1, victim reference 1).",
        "4, Check expiration: killer 1, victim 0, days elapsed 1.",
        "1, Pkills file updated with 1 records.",
    };
    EXPECT_EQ(logged_lines(messages), expected);
    check_history(current);
}

// Resolve missing IDs and check the references that survive the next append.
void check_missing_references()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    const std::time_t now = std::time(nullptr);
    const std::string prefix = timestamp(now);
    const std::string zero = prefix + "\x00\x00\x00\x00\x01\x02\x00\x00"
                               "\x08\x09\x00\x00\x21\x00\x00\x00\xf9\xff\xff\xff"s;
    const std::string last = prefix + "\x01\x02\x00\x00\xfd\xff\xff\x7f"
                               "\x09\x08\x00\x00\x44\x00\x00\x00\xf1\xff\xff\xff"s;
    const std::string beyond = prefix + "\xfe\xff\xff\x7f\x2a\x00\x00\x00"
                                 "\x05\x06\x00\x00\x11\x00\x00\x00\xf5\xff\xff\xff"s;
    const std::string cleared = prefix + "\x2a\x00\x00\x00\xff\xff\xff\xff"
                                  "\x06\x05\x00\x00\x42\x00\x00\x00\xf6\xff\xff\xff"s;
    std::string input = zero + last + beyond + cleared;
    input[14] = '\x41';
    input[24 + 15] = '\x72';
    ASSERT_NO_FATAL_FAILURE(seed_history(input));
    ASSERT_EQ(pkill_read_file(HISTORY), 4);
    ASSERT_NE(pkill_tab, nullptr);
    EXPECT_EQ(pkill_tab[0].killer, 0);
    constexpr std::int32_t INT32_MAXIMUM = std::numeric_limits<std::int32_t>::max();
    EXPECT_EQ(pkill_tab[1].victim, INT32_MAXIMUM - 2);
    EXPECT_EQ(pkill_tab[2].killer, INT32_MAXIMUM - 1);
    EXPECT_EQ(pkill_tab[3].victim, -1);
    ASSERT_EQ(pkill_update_player_tab(pkill_tab, 4), 4);
    EXPECT_EQ(pkill_tab[0].killer, -2);
    EXPECT_EQ(pkill_tab[0].victim, 0);
    EXPECT_EQ(pkill_tab[1].killer, 0);
    EXPECT_EQ(pkill_tab[1].victim, -INT32_MAXIMUM);
    EXPECT_EQ(pkill_tab[2].killer, -1);
    EXPECT_EQ(pkill_tab[2].victim, 1);
    EXPECT_EQ(pkill_tab[3].killer, 1);
    EXPECT_EQ(pkill_tab[3].victim, -1);
    EXPECT_EQ(player_table[0].warpoints, 61);
    EXPECT_EQ(player_table[1].warpoints, 55);
    check_history(input);

    testing::internal::CaptureStderr();
    const int appended = pkill_update_file(HISTORY, pkill_tab, 4);
    const std::string diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_EQ(appended, 2);
    const std::string dropped = "SYSERR: pkill_update_file: dropping a pkill record with no idnum to write ";
    expect_log(diagnostic, 1, dropped + "(killer reference -1, victim reference 1).");
    expect_log(diagnostic, 1, dropped + "(killer reference 1, victim reference -1).");
    check_history(input + zero + last);
    pkill_delete_file(HISTORY);
    check_history("");
}

// A fresh process starts with empty private leaderboards and zero raw side points.
void check_rankings_across_boots()
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    ASSERT_EQ(pkill_get_good_fame(), 0);
    ASSERT_EQ(pkill_get_evil_fame(), 0);

    // 30 * 1 / 7 truncates to four days. A level-zero killer gets just one day.
    // Sample the middle of each whole-day bucket so crossing midnight is harmless.
    const std::time_t before = std::time(nullptr);
    const std::time_t middle = before - DAY / 2;
    const std::string recent = timestamp(middle - 3 * DAY) + "\x01\x02\x00\x00\x2a\x00\x00\x00"
                                                      "\x07\x01\x00\x00\xf4\x01\x00\x00\x9c\xff\xff\xff"s;
    const std::string expired = timestamp(middle - 4 * DAY) + "\x2a\x00\x00\x00\x01\x02\x00\x00"
                                                       "\x07\x01\x00\x00\x84\x03\x00\x00\x38\xff\xff\xff"s;
    const std::string zero_recent = timestamp(middle) + "\x2a\x00\x00\x00\x01\x02\x00\x00"
                                                 "\x00\x02\x00\x00\x2c\x01\x00\x00\x9c\xff\xff\xff"s;
    const std::string zero_expired = timestamp(middle - DAY) + "\x01\x02\x00\x00\x2a\x00\x00\x00"
                                                        "\x00\x02\x00\x00\x2c\x01\x00\x00\x9c\xff\xff\xff"s;
    ASSERT_NO_FATAL_FAILURE(seed_history(recent + expired + zero_recent + zero_expired));
    testing::internal::CaptureStderr();
    boot_pkills();
    const std::string first = testing::internal::GetCapturedStderr();
    expect_log(first, 1, "Pkills read: 4");
    expect_log(first, 1, "Updated player table with 4 pkills from file.");
    expect_log(first, 1, "Pkill file deleted.");
    expect_log(first, 1, "Pkills file updated with 2 records.");
    expect_log(first, 4, "Check expiration: killer 0, victim 1, days elapsed 3.");
    expect_log(first, 4, "Check expiration: killer 1, victim 0, days elapsed 4.");
    expect_log(first, 4, "Check expiration: killer 1, victim 0, days elapsed 0.");
    expect_log(first, 4, "Check expiration: killer 0, victim 1, days elapsed 1.");
    ASSERT_EQ(pkill_get_total(), 4);
    ASSERT_EQ(player_table[0].warpoints, 500);
    ASSERT_EQ(player_table[1].warpoints, 1000);
    ASSERT_EQ(player_table[0].rank, 0);
    ASSERT_EQ(player_table[1].rank, 0);
    ASSERT_EQ(player_table[0].totalrank, 1);
    ASSERT_EQ(player_table[1].totalrank, 0);
    ASSERT_EQ(pkill_get_good_fame(), 5);
    ASSERT_EQ(pkill_get_evil_fame(), 10);
    ASSERT_NO_FATAL_FAILURE(check_history(recent + zero_recent));

    ASSERT_NO_FATAL_FAILURE(history.reset_for_reboot());
    testing::internal::CaptureStderr();
    boot_pkills();
    const std::string second = testing::internal::GetCapturedStderr();
    const std::time_t after = std::time(nullptr);
    EXPECT_GE(after, before);
    EXPECT_LT(after - before, DAY / 2);
    expect_log(second, 1, "Pkills read: 2");
    expect_log(second, 1, "Updated player table with 2 pkills from file.");
    expect_log(second, 1, "Pkills file updated with 2 records.");
    EXPECT_EQ(pkill_get_total(), 2);
    EXPECT_EQ(player_table[0].warpoints, 400);
    EXPECT_EQ(player_table[1].warpoints, 200);
    EXPECT_EQ(player_table[0].rank, 0);
    EXPECT_EQ(player_table[1].rank, 0);
    EXPECT_EQ(player_table[0].totalrank, 0);
    EXPECT_EQ(player_table[1].totalrank, 1);
    EXPECT_EQ(pkill_get_good_fame(), 4);
    EXPECT_EQ(pkill_get_evil_fame(), 2);
    check_history(recent + zero_recent);
}

TEST(LegacyPkill, AKillWithNobodyToCreditCreatesAMissingHistoryAndLeavesAnExistingOneAlone)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    IndexedPlayer victim(0, 30);
    // An ordinary mob earns no credit for a kill.
    char mob_name[] = "a wolf";
    char_data mob { };
    mob.player.short_descr = mob_name;
    mob.player.level = 12;
    mob.specials2.act = MOB_ISNPC;
    mob.specials.fighting = &victim.character;
    const ScopedGlobal<char_data*> fighters { combat_list, &mob };

    testing::internal::CaptureStderr();
    pkill_create(&victim.character);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
    ASSERT_NO_FATAL_FAILURE(check_history(""));

    // An expired row, which any rewrite would drop.
    const std::string expired = "\x00\x00\x00\x00\x2a\x00\x00\x00\x01\x02\x00\x00"
                                "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"s;
    ASSERT_NO_FATAL_FAILURE(seed_history(expired));
    testing::internal::CaptureStderr();
    pkill_create(&victim.character);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
    check_history(expired);
    EXPECT_EQ(pkill_get_total(), 0);
    EXPECT_EQ(player_table[0].warpoints, 0);
}

TEST(LegacyPkill, BootWithoutAHistoryLogsEveryStepAndLeavesAnEmptyFile)
{
    ScopedKillHistory history;
    ASSERT_NO_FATAL_FAILURE(history.prepare());
    testing::internal::CaptureStderr();
    boot_pkills();
    const std::string messages = testing::internal::GetCapturedStderr();
    const std::vector<std::string> expected {
        "1, read_pkill_file: pkill file 'misc/pklist' does not exist.",
        "1, Pkills read: 0",
        "1, Updated player table with 0 pkills from file.",
        "1, Pkill file deleted.",
        "1, Pkills file updated with 0 records.",
    };
    EXPECT_EQ(logged_lines(messages), expected);
    EXPECT_EQ(pkill_get_total(), 0);
    check_history("");
}

// Re-exec instead of forking with rankings and fractional side fame from earlier tests.
TEST(LegacyPkill, AppendsRepresentableMissingIdsAndDropsClearedReferences)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_missing_references);
}

TEST(LegacyPkill, SavesAnOrcFollowersKillThatTheImporterDecodesWithoutAKiller)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_follower_kill);
}

TEST(LegacyPkill, KeepsRowsWithLostPlayerIdsThatTheImporterDecodes)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_lost_player_ids);
}

TEST(LegacyPkill, AppliesExpiredPointsBeforePruningThenRebuildsRanksFromSurvivors)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_rankings_across_boots);
}

TEST(LegacyPkill, ASecondKillAddsOnlyItsOwnRow)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_two_kills);
}

TEST(LegacyPkill, ALevel40KillingALevel1EntersTheTableButNotTheFile)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_level_40_killing_level_1);
}

TEST(LegacyPkill, ALevel31KillingALevel1ScoresPointsButIsNotSaved)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_level_31_killing_level_1);
}

TEST(LegacyPkill, BootLogsItsStepsAndEachRowInOrder)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_boot_log_order);
}

} // namespace
