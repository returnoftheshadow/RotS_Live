// What staff commands read from, write to and remove of a player who is not in the game.
#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "saved_files.h"
#include "scoped_global.h"
#include "test_connection.h"

#include "account_management.h"
#include "account_management_storage.h"
#include "db.h"
#include "interpre.h"
#include "pkill.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

ACMD(do_delete);
ACMD(do_whois);
ACMD(do_wizset);
ACMD(do_wizstat);
void build_directory(const char* TheDir);
extern PKILL* pkill_tab;
extern int pkill_tab_len;
extern long top_idnum;

namespace {

using namespace login_tests;
using rots_tests::read_saved_file;

// The character an account owns.
constexpr char LINKED_NAME[] = "legolas";
constexpr int LINKED_LEVEL = 45;
constexpr long LINKED_ID = 5252;
// The character no account owns, whose file is in the old format.
constexpr char UNOWNED_NAME[] = "gimli";
constexpr int UNOWNED_LEVEL = 30;
constexpr long UNOWNED_ID = 7070;
// Its password, which the game stores as it is.
constexpr char UNOWNED_PASSWORD[] = "LegacyPw1";
// Where the game keeps the files of a name that starts with G, and those of deleted characters.
constexpr char UNOWNED_FOLDER[] = "players/F-J/";
constexpr char ARCHIVE_FOLDER[] = "players/ZZZ";
// The archived file of the character no account owns.
constexpr char ARCHIVED_FILE[] = "players/ZZZ/gimli";
// The archived file of the character the account owns.
constexpr char ARCHIVED_LINKED_FILE[] = "players/ZZZ/legolas";
// The title both characters have.
constexpr char TITLE[] = "the Unseen";
constexpr int SAVED_GOLD = 321;
constexpr int NEW_GOLD = 500;

// What `wizset file` ends with.
constexpr std::string_view SAVED_REPLY = "Saved in file.\n\r";
// What `delete` answers when the character stays.
constexpr std::string_view NOT_DELETED_REPLY = "That character could not be deleted; check the log.\n\r";

// Whether text holds part.
bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

bool file_exists(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

void write_file(const std::filesystem::path& path, std::string_view text)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    ASSERT_TRUE(file) << "Could not write " << path;
}

// The paths of the files in the folder of the character no account owns.
std::vector<std::string> unowned_character_files()
{
    std::vector<std::string> paths;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(UNOWNED_FOLDER, error); !error && entry != std::filesystem::directory_iterator();
        entry.increment(error)) {
        paths.push_back(entry->path().generic_string());
    }
    EXPECT_FALSE(error) << error.message();
    return paths;
}

// What the account's record and the three files of its character hold, in that order.
std::vector<std::string> linked_character_files()
{
    return {
        read_saved_file(account::account_file_path(".", ACCOUNT_EMAIL)),
        read_saved_file(account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME)),
        read_saved_file(account::account_character_object_path(".", ACCOUNT_NAME, LINKED_NAME)),
        read_saved_file(account::account_character_exploits_path(".", ACCOUNT_NAME, LINKED_NAME)),
    };
}

// Reads a character as the game does, through the player index.
::testing::AssertionResult load_offline_character(std::string name, char_file_u& out_stored_character)
{
    if (load_char(name.data(), &out_stored_character) < 0) {
        return ::testing::AssertionFailure() << name << " cannot be loaded";
    }
    return ::testing::AssertionSuccess();
}

// Gandalf, an implementor, is in the game, and the characters he asks about are not.
class OfflinePlayerTest : public LoginWorldTest {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(LoginWorldTest::SetUp());
        gandalf = create_character_in_game("gandalf", LEVEL_IMPL, 9595);
        gandalf->desc = &connection.descriptor();
        connection.descriptor().character = gandalf;
        place_in_room(*gandalf, LOAD_ROOM_RNUM);
    }

    // Adds a character kept in the account's folder to the player index.
    static void index_linked_character(char_file_u stored_character)
    {
        const std::string path = account::account_character_player_path(".", ACCOUNT_NAME, stored_character.name);
        std::string error_message;
        ASSERT_TRUE(update_player_index_entry_from_store(&stored_character, path.c_str(), &error_message)) << error_message;
    }

    // Gives the account a character who left the game in load_room.
    void add_linked_character(int load_room = LOAD_ROOM_VNUM)
    {
        char_file_u legolas = make_stored_character(LINKED_NAME, LINKED_LEVEL, LINKED_ID);
        legolas.specials2.load_room = load_room;
        legolas.points.gold = SAVED_GOLD;
        std::snprintf(legolas.title, sizeof(legolas.title), "%s", TITLE);
        ASSERT_TRUE(link_character(legolas));
        ASSERT_NO_FATAL_FAILURE(index_linked_character(legolas));
    }

    // Has the game save a character no account owns, which writes a file in the old format.
    static void add_unowned_character()
    {
        std::error_code error;
        std::filesystem::create_directories(UNOWNED_FOLDER, error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_GE(create_entry(UNOWNED_NAME), 0);
        char_file_u gimli = make_stored_character(UNOWNED_NAME, UNOWNED_LEVEL, UNOWNED_ID);
        gimli.points.gold = SAVED_GOLD;
        std::snprintf(gimli.title, sizeof(gimli.title), "%s", TITLE);

        TestConnection saving_connection(CON_PLYNG);
        descriptor_data& descriptor = saving_connection.descriptor();
        std::snprintf(descriptor.pwd, sizeof(descriptor.pwd), "%s", UNOWNED_PASSWORD);
        char_data* character = nullptr;
        CREATE(character, struct char_data, 1);
        clear_char(character, MOB_VOID);
        register_pc_char(character);
        store_to_char(&gimli, character);
        character->desc = &descriptor;
        descriptor.character = character;
        ASSERT_TRUE(save_char(character, LOAD_ROOM_VNUM, 0));
        ASSERT_EQ(unowned_character_files().size(), 1u);
    }

    // Has gandalf give command the argument, and returns what he reads.
    std::string run(void (*command)(char_data*, char*, waiting_type*, int, int), std::string argument)
    {
        connection.clear_output();
        command(gandalf, argument.data(), nullptr, 0, 0);
        return connection.output();
    }

    // The highest player ID given out, which indexing a character raises.
    rots_tests::ScopedGlobal<long> highest_player_id { top_idnum, 0 };
    // Gandalf's connection, which frees him.
    TestConnection connection { CON_PLYNG };
    char_data* gandalf = nullptr;
};

} // namespace

TEST_F(OfflinePlayerTest, DeletingACharacterNoAccountOwnsArchivesItsFileAndRemovesTheRest)
{
    ASSERT_NO_FATAL_FAILURE(add_unowned_character());
    const std::string character_file = unowned_character_files().front();
    const std::string saved_character = read_saved_file(character_file);
    const std::string object_file = account::legacy_object_file_path(".", UNOWNED_NAME);
    const std::string exploits_file = account::legacy_exploits_file_path(".", UNOWNED_NAME);
    ASSERT_NO_FATAL_FAILURE(write_file(object_file, "objects"));
    ASSERT_NO_FATAL_FAILURE(write_file(exploits_file, "exploits"));
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directory(ARCHIVE_FOLDER, error)) << error.message();

    EXPECT_EQ(run(do_delete, "gimli rots"), "");

    EXPECT_EQ(read_saved_file(ARCHIVED_FILE), saved_character);
    EXPECT_FALSE(file_exists(character_file));
    EXPECT_FALSE(file_exists(object_file));
    EXPECT_FALSE(file_exists(exploits_file));
    EXPECT_EQ(find_player_in_table(UNOWNED_NAME, -1), -1);
    EXPECT_EQ(find_player_in_table("", UNOWNED_ID), -1);
}

// The next boot finds the file again, so the character is back, but without what it owned and did.
TEST_F(OfflinePlayerTest, ADeletedCharacterWhoseFileCannotBeArchivedIsForgottenOnlyUntilTheNextBoot)
{
    ASSERT_NO_FATAL_FAILURE(add_unowned_character());
    const std::string character_file = unowned_character_files().front();
    const std::string saved_character = read_saved_file(character_file);
    const std::string object_file = account::legacy_object_file_path(".", UNOWNED_NAME);
    const std::string exploits_file = account::legacy_exploits_file_path(".", UNOWNED_NAME);
    ASSERT_NO_FATAL_FAILURE(write_file(object_file, "objects"));
    ASSERT_NO_FATAL_FAILURE(write_file(exploits_file, "exploits"));

    testing::internal::CaptureStderr();
    const std::string reply = run(do_delete, "gimli rots");
    testing::internal::GetCapturedStderr();

    EXPECT_EQ(reply, "");
    EXPECT_EQ(read_saved_file(character_file), saved_character);
    EXPECT_FALSE(file_exists(object_file));
    EXPECT_FALSE(file_exists(exploits_file));
    EXPECT_EQ(find_player_in_table(UNOWNED_NAME, -1), -1);
    build_directory(UNOWNED_FOLDER);
    EXPECT_GE(find_player_in_table(UNOWNED_NAME, -1), 0);
}

// The character is not in the game, so its kill records are all that the refused deletion takes.
TEST_F(OfflinePlayerTest, ACharacterInAccountStorageThatNoAccountListsIsNotDeletedButLosesItsKillRecords)
{
    const char_file_u unlisted = make_stored_character(LINKED_NAME, LINKED_LEVEL, LINKED_ID);
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, unlisted, &error_message)) << error_message;
    ASSERT_NO_FATAL_FAILURE(index_linked_character(unlisted));
    const int player_index = find_player_in_table(LINKED_NAME, -1);
    ASSERT_GE(player_index, 0);
    const std::string character_file = account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME);
    const std::string saved_character = read_saved_file(character_file);
    PKILL kill { };
    kill.killer = player_index;
    kill.victim = player_index;
    const rots_tests::ScopedGlobal<PKILL*> only_kill { pkill_tab, &kill };
    const rots_tests::ScopedGlobal<int> one_kill { pkill_tab_len, 1 };

    EXPECT_EQ(run(do_delete, "legolas rots"), NOT_DELETED_REPLY);

    EXPECT_EQ(find_player_in_table(LINKED_NAME, -1), player_index);
    EXPECT_EQ(read_saved_file(character_file), saved_character);
    EXPECT_EQ(kill.killer, -1);
    EXPECT_EQ(kill.victim, -1);
}

TEST_F(OfflinePlayerTest, ALinkedCharacterThatCannotBeArchivedIsNotDeleted)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    const std::vector<std::string> saved_before = linked_character_files();
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directories(ARCHIVED_LINKED_FILE, error)) << error.message();

    EXPECT_EQ(run(do_delete, "legolas rots"), NOT_DELETED_REPLY);

    EXPECT_EQ(linked_character_files(), saved_before);
    EXPECT_GE(find_player_in_table(LINKED_NAME, -1), 0);
}

// The archive is written before the account is changed and removed when that fails, so an earlier
// character's archive is gone although nobody was deleted.
TEST_F(OfflinePlayerTest, ADeletionTheAccountCannotSaveKeepsTheCharacterButLosesAnEarlierArchive)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    ASSERT_NO_FATAL_FAILURE(write_file(ARCHIVED_LINKED_FILE, "an earlier legolas"));
    const std::vector<std::string> saved_before = linked_character_files();
    ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(account::account_file_path(".", ACCOUNT_EMAIL)));

    EXPECT_EQ(run(do_delete, "legolas rots"), NOT_DELETED_REPLY);

    EXPECT_EQ(linked_character_files(), saved_before);
    EXPECT_GE(find_player_in_table(LINKED_NAME, -1), 0);
    EXPECT_FALSE(file_exists(ARCHIVED_LINKED_FILE));
}

TEST_F(OfflinePlayerTest, WizsetFileReplacesTheFileOfACharacterNoAccountOwns)
{
    ASSERT_NO_FATAL_FAILURE(add_unowned_character());
    const std::string old_file = unowned_character_files().front();

    const std::string reply = run(do_wizset, "file gimli level 31");

    EXPECT_EQ(reply, "gimli's level set to 31.\n\r" + std::string(SAVED_REPLY));
    const std::vector<std::string> files = unowned_character_files();
    ASSERT_EQ(files.size(), 1u);
    EXPECT_NE(files.front(), old_file) << "the level is part of the file's name";
    const int player_index = find_player_in_table(UNOWNED_NAME, -1);
    ASSERT_GE(player_index, 0);
    EXPECT_EQ(player_table[player_index].ch_file, files.front());
    EXPECT_EQ(player_table[player_index].level, 31);
    char_file_u saved_character { };
    ASSERT_TRUE(load_offline_character(UNOWNED_NAME, saved_character));
    EXPECT_EQ(saved_character.level, 31);
    EXPECT_EQ(saved_character.points.gold, SAVED_GOLD);
    EXPECT_EQ(saved_character.specials2.idnum, UNOWNED_ID);
    EXPECT_EQ(saved_character.specials2.load_room, LOAD_ROOM_VNUM);
    EXPECT_STREQ(saved_character.title, TITLE);
    EXPECT_STREQ(saved_character.pwd, UNOWNED_PASSWORD);
}

// The save counts as a login, so `whois` then says the character was seen just now.
TEST_F(OfflinePlayerTest, WizsetFileKeepsWhatItDoesNotSetButMovesTheLastLogin)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    const int player_index = find_player_in_table(LINKED_NAME, -1);
    ASSERT_EQ(player_table[player_index].log_time, 0);
    const std::time_t before = std::time(nullptr);

    const std::string reply = run(do_wizset, "file legolas gold 500");

    EXPECT_EQ(reply, "legolas's gold set to 500.\n\r" + std::string(SAVED_REPLY));
    char_file_u saved_character { };
    ASSERT_TRUE(read_stored_character(LINKED_NAME, saved_character));
    EXPECT_EQ(saved_character.points.gold, NEW_GOLD);
    EXPECT_EQ(saved_character.level, LINKED_LEVEL);
    EXPECT_EQ(saved_character.specials2.idnum, LINKED_ID);
    EXPECT_EQ(saved_character.specials2.load_room, LOAD_ROOM_VNUM);
    EXPECT_STREQ(saved_character.title, TITLE);
    EXPECT_GE(saved_character.last_logon, before);
    EXPECT_GE(player_table[player_index].log_time, before);
}

TEST_F(OfflinePlayerTest, WizsetFileSaysItSavedEvenWhenTheFileCannotBeWritten)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    const std::string character_file = account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME);
    const std::string saved_before = read_saved_file(character_file);
    ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(character_file));

    const std::string reply = run(do_wizset, "file legolas level 46");

    EXPECT_TRUE(contains(reply, SAVED_REPLY)) << reply;
    EXPECT_EQ(read_saved_file(character_file), saved_before);
    // The index has the new level all the same.
    EXPECT_EQ(player_table[find_player_in_table(LINKED_NAME, -1)].level, 46);
}

TEST_F(OfflinePlayerTest, WhoisReadsTheTitleFromTheFileOfEitherKind)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    ASSERT_NO_FATAL_FAILURE(add_unowned_character());
    const std::string linked_file = account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME);
    const std::string unowned_file = unowned_character_files().front();
    const std::string linked_before = read_saved_file(linked_file);
    const std::string unowned_before = read_saved_file(unowned_file);

    const std::string linked_answer = run(do_whois, LINKED_NAME);
    const std::string unowned_answer = run(do_whois, UNOWNED_NAME);

    EXPECT_TRUE(contains(linked_answer, "Legolas the Unseen is a level 45 ")) << linked_answer;
    EXPECT_TRUE(contains(linked_answer, "Last seen ")) << linked_answer;
    EXPECT_TRUE(contains(unowned_answer, "Gimli the Unseen is a level 30 ")) << unowned_answer;
    EXPECT_TRUE(contains(unowned_answer, "Last seen ")) << unowned_answer;
    EXPECT_EQ(read_saved_file(linked_file), linked_before);
    EXPECT_EQ(unowned_character_files(), std::vector<std::string> { unowned_file });
    EXPECT_EQ(read_saved_file(unowned_file), unowned_before);
}

// The level comes from the player index and only the title from the file, which is looked up by
// what was typed. A damaged file and a player ID both leave the title out.
TEST_F(OfflinePlayerTest, WhoisLeavesOutTheTitleOfADamagedFileOrWhenAskedByPlayerId)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());

    const std::string answer_by_id = run(do_whois, std::to_string(LINKED_ID));
    ASSERT_NO_FATAL_FAILURE(write_file(account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME), "damaged"));
    const std::string damaged_answer = run(do_whois, LINKED_NAME);

    EXPECT_TRUE(contains(answer_by_id, "Legolas  is a level 45 ")) << answer_by_id;
    EXPECT_TRUE(contains(damaged_answer, "Legolas  is a level 45 ")) << damaged_answer;
}

// The saved room's number is taken for the room's place in the world, so the room shown is
// whichever room has that place.
TEST_F(OfflinePlayerTest, StatFileShowsTheSavedCharacterWithItsRoomNumberTakenForAnIndex)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character(LOAD_ROOM_RNUM));
    const std::string character_file = account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME);
    const std::string saved_before = read_saved_file(character_file);

    const std::string answer = run(do_wizstat, "file legolas");

    EXPECT_TRUE(contains(answer, "PC 'legolas'  IDNum: [ 5252]")) << answer;
    EXPECT_TRUE(contains(answer, "In room [ 3001]")) << answer;
    EXPECT_TRUE(contains(answer, "Title: the Unseen\n\r")) << answer;
    EXPECT_TRUE(contains(answer, "Coins: [      321]")) << answer;
    EXPECT_EQ(read_saved_file(character_file), saved_before);
}

TEST_F(OfflinePlayerTest, StatFileReadsTheFileOfACharacterNoAccountOwns)
{
    ASSERT_NO_FATAL_FAILURE(add_unowned_character());

    const std::string answer = run(do_wizstat, "file gimli");

    EXPECT_TRUE(contains(answer, "PC 'gimli'  IDNum: [ 7070]")) << answer;
    EXPECT_TRUE(contains(answer, "Title: the Unseen\n\r")) << answer;
}

TEST_F(OfflinePlayerTest, StatFileSaysThereIsNoSuchPlayerWhenTheFileIsDamaged)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    ASSERT_NO_FATAL_FAILURE(write_file(account::account_character_player_path(".", ACCOUNT_NAME, LINKED_NAME), "damaged"));

    EXPECT_EQ(run(do_wizstat, "file legolas"), "There is no such player.\n\r");
}

TEST_F(OfflinePlayerTest, StatFileRefusesACharacterOfAHigherLevel)
{
    ASSERT_NO_FATAL_FAILURE(add_linked_character());
    gandalf->player.level = LINKED_LEVEL - 1;

    EXPECT_EQ(run(do_wizstat, "file legolas"), "Sorry, you can't do that.\n\r");
}
