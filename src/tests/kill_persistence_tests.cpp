#include "operational_test_root.h"
#include "scoped_global.h"
#include "test_storage.h"
#include "world_fixture.h"

#include "../db.h"
#include "../kill_persistence.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

extern player_index_element* player_table;
extern int top_of_p_table;
extern descriptor_data* descriptor_list;
extern char_data* combat_list;
extern void* create_pointer;

namespace {

using rots_tests::ScopedGlobal;
using rots_tests::ScopedKillRedirect;

// Long enough to be read as kills if the game opens the file itself.
constexpr char STAND_IN_TEXT[] = "This file holds no kills. Only a test reads it, to see whether it changed.";

// Places in the player table.
constexpr int REED = 0;
constexpr int ASH = 1;
constexpr int MOSS = 2;
constexpr int REED_ID = 513;
constexpr int ASH_ID = 42;
constexpr int MOSS_ID = 77;
constexpr int MISSING_ID = 99; // Belongs to nobody in the table.

using Lines = std::vector<std::string>;

// Everything a row holds except its time.
std::string described(const PKILL& kill)
{
    std::ostringstream text;
    text << "killer " << kill.killer << " level " << static_cast<int>(kill.killer_level) << " points "
         << kill.killer_points << ", victim " << kill.victim << " level " << static_cast<int>(kill.victim_level)
         << " points " << kill.victim_points;
    return text.str();
}

// Notes each call, followed by the rows it was given.
class KillRecorder : public KillPersistence {
public:
    [[nodiscard]] int load() override
    {
        calls.push_back("load");
        EXPECT_EQ(pkill_tab_len, 0) << "The table must be empty when the kills are loaded";
        const int count = static_cast<int>(recorded_kills.size());
        __pkill_extend_tab(count);
        for (int index = 0; index < count; ++index) {
            pkill_copy(&pkill_tab[index], &recorded_kills[index]);
        }
        return count;
    }

    int replace(const PKILL* kills, int count) override
    {
        note("replace", kills, count);
        return kept_count;
    }

    void add(const PKILL* kills, int count) override { note("add", kills, count); }

    std::vector<PKILL> recorded_kills; // What a load finds, with players named by ID.
    int kept_count = 0; // What replace() answers.
    Lines calls; // In the order they came.
    std::vector<PKILL> given_rows; // Every row that replace() and add() were given.

private:
    void note(const std::string& action, const PKILL* kills, int count)
    {
        calls.push_back(action + " " + std::to_string(count));
        for (int index = 0; index < count; ++index) {
            calls.push_back(described(kills[index]));
            given_rows.push_back(kills[index]);
        }
    }
};

// Three known players and an empty kill table. A recorder is the storage, and a stand-in lies
// where the kill file would be.
class KillGame {
public:
    KillGame()
    {
        set_player(REED, REED_ID, RACE_HUMAN);
        set_player(ASH, ASH_ID, RACE_ORC);
        set_player(MOSS, MOSS_ID, RACE_ORC);
    }

    ~KillGame() { std::free(pkill_tab); }

    KillGame(const KillGame&) = delete;
    KillGame& operator=(const KillGame&) = delete;

    void prepare()
    {
        ASSERT_TRUE(sandbox.enter());
        ASSERT_NO_FATAL_FAILURE(file.create(PKILL_FILE, STAND_IN_TEXT));
        redirect.emplace(recorder);
    }

    // Forget every kill in memory, as a restart does.
    void empty_table()
    {
        std::free(std::exchange(pkill_tab, nullptr));
        pkill_tab_len = 0;
    }

    rots_tests::StandInFile file; // Shows whether the game touches the kill file.
    KillRecorder recorder; // The storage while the redirect lasts.
    std::optional<ScopedKillRedirect> redirect; // Reset it to use the server's files.

private:
    void set_player(int index, int idnum, int race)
    {
        player_index_element& player = players[index];
        player.name = names[index].data();
        player.idnum = idnum;
        player.race = race;
        player.rank = PKILL_UNRANKED;
        player.totalrank = PKILL_UNRANKED;
    }

    OperationalTestRoot sandbox; // Owns the temporary working directory.
    std::array<std::string, 3> names { "reed", "ash", "moss" }; // Borrowed by the player table.
    std::array<player_index_element, 3> players { }; // The player table.
    ScopedGlobal<player_index_element*> table { player_table, players.data() }; // Makes the players known.
    ScopedGlobal<int> last_player { top_of_p_table, MOSS }; // No player after them.
    ScopedGlobal<descriptor_data*> descriptors { descriptor_list, nullptr }; // Nobody reads the staff log.
    ScopedGlobal<PKILL*> kills { pkill_tab, nullptr }; // Starts without kills.
    ScopedGlobal<int> kill_count { pkill_tab_len, 0 }; // Starts without kills.
    ScopedGlobal<void*> allocation { create_pointer, nullptr }; // Restores CREATE's scratch pointer.
    ScopedGlobal<int> release { global_release_flag, 1 }; // Lets RELEASE free memory.
};

// Makes <out_character> a player from the table.
void become_player(char_data& out_character, int index, int level)
{
    const player_index_element& entry = player_table[index];
    out_character.player.name = entry.name;
    out_character.player.race = entry.race;
    out_character.player.level = level;
    out_character.specials2.idnum = entry.idnum;
}

// Lets the server record the victim's death, and returns what it logged.
std::string log_of_death(const char_data& victim)
{
    testing::internal::CaptureStderr();
    pkill_create(&victim);
    return testing::internal::GetCapturedStderr();
}

// Each logged message, without its category and time.
Lines logged_messages(const std::string& log)
{
    constexpr char TIME_END[] = " :: ";
    Lines messages;
    std::istringstream input(log);
    std::string line;
    while (std::getline(input, line)) {
        const std::size_t time_end = line.find(TIME_END);
        if (time_end != std::string::npos) {
            line.erase(0, time_end + sizeof(TIME_END) - 1);
        }
        messages.push_back(line);
    }
    return messages;
}

// One recorded killer is unknown, and that kill is long past, yet both rows reach the storage.
void check_boot()
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    const int now = static_cast<int>(std::time(nullptr));
    game.recorder.recorded_kills = {
        { now, ASH_ID, REED_ID, 20, 30, 1500, -1500 },
        { 1000, MISSING_ID, REED_ID, 12, 30, 480, -480 },
    };
    game.recorder.kept_count = 1;

    testing::internal::CaptureStderr();
    boot_pkills();
    const std::string log = testing::internal::GetCapturedStderr();

    const Lines expected_calls {
        "load",
        "replace 2",
        "killer 1 level 20 points 1500, victim 0 level 30 points -1500",
        "killer -101 level 12 points 480, victim 0 level 30 points -480",
    };
    ASSERT_EQ(game.recorder.calls, expected_calls);
    EXPECT_EQ(game.recorder.given_rows[0].kill_time, now);
    EXPECT_EQ(game.recorder.given_rows[1].kill_time, 1000);
    EXPECT_EQ(player_table[ASH].warpoints, 1500);
    EXPECT_EQ(player_table[REED].warpoints, -1500 - 480);
    EXPECT_EQ(player_table[ASH].rank, 0);
    EXPECT_EQ(pkill_get_total(), 2) << "Old kills stay in the table until the next boot";
    const Lines expected_log {
        "Pkills read: 2",
        "Updated player table with 2 pkills from file.",
        "Pkills file updated with 1 records.",
    };
    EXPECT_EQ(logged_messages(log), expected_log) << "The last line reports what replace() returned";
    game.file.expect_untouched();
}

// Two orcs kill reed, whom ash had killed before.
void check_new_rows()
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    __pkill_extend_tab(1);
    pkill_tab[0] = { 1000, ASH, REED, 20, 30, 1500, -1500 };
    char_data victim { };
    become_player(victim, REED, 30);
    char_data second_killer { };
    become_player(second_killer, MOSS, 10);
    second_killer.specials.fighting = &victim;
    char_data first_killer { };
    become_player(first_killer, ASH, 20);
    first_killer.specials.fighting = &victim;
    first_killer.next_fighting = &second_killer;
    const ScopedGlobal<char_data*> fighters { combat_list, &first_killer };

    const std::time_t before = std::time(nullptr);
    const std::string log = log_of_death(victim);
    const std::time_t after = std::time(nullptr);

    // Each killer scores 30 * 1000 / (30 * 30) = 33 points for each of its levels.
    const Lines expected_calls {
        "add 2",
        "killer 1 level 20 points 660, victim 0 level 30 points -660",
        "killer 2 level 10 points 330, victim 0 level 30 points -330",
    };
    EXPECT_EQ(game.recorder.calls, expected_calls);
    for (const PKILL& kill : game.recorder.given_rows) {
        EXPECT_GE(kill.kill_time, before);
        EXPECT_LE(kill.kill_time, after);
    }
    EXPECT_EQ(player_table[REED].warpoints, -660 - 330);
    EXPECT_EQ(logged_messages(log), Lines({ "Creating pkill: ash killed reed.", "Creating pkill: moss killed reed." }))
        << "Only the storage checks whether a kill has expired";
    game.file.expect_untouched();
}

// A kill of a level 1 by a level 31 expires at once. That is for the storage to decide.
void check_expired_new_row()
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    char_data victim { };
    become_player(victim, REED, 1);
    char_data killer { };
    become_player(killer, ASH, 31);
    killer.specials.fighting = &victim;
    const ScopedGlobal<char_data*> fighters { combat_list, &killer };
    log_of_death(victim);
    const Lines expected_calls {
        "add 1",
        "killer 1 level 31 points 31, victim 0 level 1 points -31",
    };
    EXPECT_EQ(game.recorder.calls, expected_calls);
    game.file.expect_untouched();
}

// These run in a child process because the rankings they change belong to the process.
TEST(KillStorageCalls, BootLoadsOnceThenReplacesOnceWithTheCountedRows)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_boot);
}

TEST(KillStorageCalls, AKillAddsOnlyItsNewRows)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_new_rows);
}

TEST(KillStorageCalls, ANewKillThatHasAlreadyExpiredStillReachesTheStorage)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    rots_tests::expect_world_fixture(check_expired_new_row);
}

TEST(KillStorageCalls, BootWithoutKillsStillReplacesTheRecord)
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    testing::internal::CaptureStderr();
    boot_pkills();
    testing::internal::GetCapturedStderr();
    EXPECT_EQ(game.recorder.calls, Lines({ "load", "replace 0" }));
    EXPECT_EQ(pkill_get_total(), 0);
    game.file.expect_untouched();
}

TEST(KillStorageCalls, ADeathWithNobodyToCreditAddsZeroRowsAndAMobsDeathAsksNothing)
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    const ScopedGlobal<char_data*> fighters { combat_list, nullptr };
    char_data victim { };
    become_player(victim, REED, 30);
    log_of_death(victim);
    EXPECT_EQ(game.recorder.calls, Lines({ "add 0" }));

    victim.specials2.act = MOB_ISNPC;
    log_of_death(victim);
    EXPECT_EQ(game.recorder.calls, Lines({ "add 0" })) << "A mob's death is no player kill";
    game.file.expect_untouched();
}

TEST(KillStorageCalls, WithoutARedirectKillsUseTheServersFile)
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    game.redirect.reset();
    const int now = static_cast<int>(std::time(nullptr));
    const PKILL first { now, ASH, REED, 20, 30, 1500, -1500 };
    const PKILL second { now, REED, MOSS, 30, 10, 330, -330 };
    // The storage logs each row it checks.
    testing::internal::CaptureStderr();
    const int kept = storage().kills.replace(&first, 1);
    storage().kills.add(&second, 1);
    const int loaded = storage().kills.load();
    testing::internal::GetCapturedStderr();

    EXPECT_EQ(kept, 1);
    ASSERT_EQ(loaded, 2) << "replace() must drop what the file held before";
    ASSERT_EQ(pkill_tab_len, 2);
    EXPECT_EQ(described(pkill_tab[0]), "killer 42 level 20 points 1500, victim 513 level 30 points -1500");
    EXPECT_EQ(described(pkill_tab[1]), "killer 513 level 30 points 330, victim 77 level 10 points -330");
    EXPECT_EQ(pkill_tab[1].kill_time, now);

    game.empty_table();
    testing::internal::CaptureStderr();
    const int kept_none = storage().kills.replace(nullptr, 0);
    const int loaded_none = storage().kills.load();
    testing::internal::GetCapturedStderr();
    EXPECT_EQ(kept_none, 0);
    EXPECT_EQ(loaded_none, 0);
    EXPECT_EQ(game.recorder.calls, Lines { });
}

TEST(KillStorageCalls, AnEndedRedirectReturnsKillsToTheEarlierDestination)
{
    KillGame game;
    ASSERT_NO_FATAL_FAILURE(game.prepare());
    KillRecorder inner_recorder;
    {
        const ScopedKillRedirect inner_redirect(inner_recorder);
        storage().kills.add(nullptr, 0);
    }
    EXPECT_EQ(inner_recorder.calls, Lines({ "add 0" }));
    EXPECT_EQ(game.recorder.calls, Lines { });

    storage().kills.add(nullptr, 0);
    EXPECT_EQ(inner_recorder.calls, Lines({ "add 0" }));
    EXPECT_EQ(game.recorder.calls, Lines({ "add 0" }));
}

} // namespace
