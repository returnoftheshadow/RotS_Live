#include "allocated_bytes.h"
#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "saved_files.h"
#include "scoped_global.h"
#include "scripted_socket.h"
#include "test_connection.h"

#include "account_management.h"
#include "account_management_storage.h"
#include "comm.h"
#include "interpre.h"
#include "objects_json.h"
#include "pkill.h"
#include "player_id_record.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

ACMD(do_dc);
ACMD(do_whois);
void check_pre_login_idle();
int process_input(struct descriptor_data* descriptor);
extern PKILL* pkill_tab;
extern int pkill_tab_len;
extern long top_idnum;

namespace {

using namespace login_tests;

// The character menu an account-backed character is shown once selected.
constexpr std::string_view ACCOUNT_CHARACTER_MENU = "\n\r"
                                                    "Welcome to Arda!\n\r"
                                                    "0) Back to Account Menu.\n\r"
                                                    "1) Enter the game.\n\r"
                                                    "3) Read the background story.\n\r"
                                                    "4) Change password.\n\r"
                                                    "5) Delete this character.\n\r"
                                                    "6) View class powers.\n\r"
                                                    "\n\r"
                                                    "   Make your choice: ";

// The character menu a character logged in without an account is shown.
constexpr std::string_view LEGACY_CHARACTER_MENU = "\n\r"
                                                   "Welcome to Arda!\n\r"
                                                   "0) Exit from the MUD.\n\r"
                                                   "1) Enter the game.\n\r"
                                                   "3) Read the background story.\n\r"
                                                   "4) Change password.\n\r"
                                                   "5) Delete this character.\n\r"
                                                   "6) View class powers.\n\r"
                                                   "\n\r"
                                                   "   Make your choice: ";

// The password of the character logged in without an account. The game compares passwords in
// plain text.
constexpr char LEGACY_PASSWORD[] = "LegacyPw1";

// The last words of the account roster's prompt.
constexpr std::string_view ROSTER_PROMPT_END = "Character number or name: ";

// Where text first appears in output, or npos.
std::size_t position_of(std::string_view output, std::string_view text)
{
    return output.find(text);
}

// Whether output ends with text.
bool ends_with(std::string_view output, std::string_view text)
{
    return output.size() >= text.size() && output.substr(output.size() - text.size()) == text;
}

// A mob for an immortal to be switched into, in no room yet. The test frees it, or leaves it to the
// connection that holds it.
char_data* create_mob()
{
    char_data* mob = nullptr;
    CREATE(mob, struct char_data, 1);
    clear_char(mob, MOB_ISNPC);
    SET_BIT(mob->specials2.act, MOB_ISNPC);
    mob->nr = -1;
    mob->player.name = copy_for_game("mob");
    return mob;
}

// One connection at the account roster, for driving the login from character selection into the
// game.
class LoginEntryTest : public LoginWorldTest {
protected:
    // Puts legacy_connection at the password prompt of a character with no account, gimli, whose
    // legacy player-table entry and password are in place and who has failed_logins recorded.
    void prepare_legacy_password_prompt(TestConnection& legacy_connection, int failed_logins, char_data** out_gimli)
    {
        std::error_code error;
        std::filesystem::create_directories("players/F-J", error);
        ASSERT_FALSE(error) << error.message();

        char_file_u stored_gimli = make_stored_character("gimli", 30, 7070);
        stored_gimli.specials2.bad_pws = failed_logins;
        const int player_index = create_entry("gimli");
        player_table[player_index].level = stored_gimli.level;
        player_table[player_index].race = stored_gimli.race;
        player_table[player_index].idnum = stored_gimli.specials2.idnum;

        descriptor_data& legacy_descriptor = legacy_connection.descriptor();
        legacy_descriptor.account_name[0] = '\0';
        legacy_descriptor.pos = player_index;
        std::snprintf(legacy_descriptor.pwd, sizeof(legacy_descriptor.pwd), "%s", LEGACY_PASSWORD);
        char_data* gimli = nullptr;
        CREATE(gimli, struct char_data, 1);
        clear_char(gimli, MOB_VOID);
        register_pc_char(gimli);
        store_to_char(&stored_gimli, gimli);
        gimli->desc = &legacy_descriptor;
        legacy_descriptor.character = gimli;
        *out_gimli = gimli;
    }

    // Selects character_name at the roster and checks the character menu followed.
    void select_from_roster(TestConnection& selecting_connection, std::string_view character_name)
    {
        selecting_connection.send(character_name);
        ASSERT_EQ(selecting_connection.state(), CON_SLCT) << selecting_connection.output();
        ASSERT_NE(selecting_connection.character(), nullptr);
    }

    // The connection logging in, waiting at the account roster.
    TestConnection connection { CON_ACCTSLCT };
};

} // namespace

TEST_F(LoginEntryTest, SelectingACharacterShowsTheMotdAndTheCharacterMenu)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_SLCT);
    ASSERT_NE(connection.character(), nullptr);
    EXPECT_STREQ(GET_NAME(connection.character()), "legolas");
    EXPECT_EQ(connection.character()->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), std::string(MORTAL_MOTD) + std::string(ACCOUNT_CHARACTER_MENU));
    ASSERT_EQ(top_of_p_table, 0);
    EXPECT_EQ(connection.descriptor().pos, 0);
    EXPECT_STREQ(player_table[0].name, "legolas");
}

TEST_F(LoginEntryTest, SelectingACharacterRemovesItsLeftoverLegacyObjectAndExploitFiles)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    const std::filesystem::path legacy_object_file = account::legacy_object_file_path(".", "legolas");
    const std::filesystem::path legacy_exploits_file = account::legacy_exploits_file_path(".", "legolas");
    for (const std::filesystem::path& leftover : { legacy_object_file, legacy_exploits_file }) {
        std::error_code error;
        std::filesystem::create_directories(leftover.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream leftover_file(leftover, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(leftover_file.is_open()) << leftover;
        leftover_file << "left over";
    }

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_SLCT);
    std::error_code error;
    EXPECT_FALSE(std::filesystem::exists(legacy_object_file, error)) << legacy_object_file;
    EXPECT_FALSE(std::filesystem::exists(legacy_exploits_file, error)) << legacy_exploits_file;
}

TEST_F(LoginEntryTest, SelectingAnImmortalShowsTheImmortalMotd)
{
    ASSERT_TRUE(link_character(make_stored_character("gandalf", LEVEL_IMMORT, 9191)));

    connection.send("gandalf");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_EQ(connection.output(), std::string(IMMORTAL_MOTD) + std::string(ACCOUNT_CHARACTER_MENU));
}

TEST_F(LoginEntryTest, SelectingACharacterShowsNoFailedLoginNoticeBecauseItsFileKeepsNoCount)
{
    // The account character file does not record failed password attempts, so a count set before
    // the file is written is gone when the character is selected.
    char_file_u legolas = make_stored_character("legolas", 45, 5252);
    legolas.specials2.bad_pws = 2;
    ASSERT_TRUE(link_character(legolas));

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_EQ(connection.output(), std::string(MORTAL_MOTD) + std::string(ACCOUNT_CHARACTER_MENU));
    ASSERT_NE(connection.character(), nullptr);
    EXPECT_EQ(connection.character()->specials2.bad_pws, 0);

    char_file_u saved { };
    ASSERT_TRUE(read_stored_character("legolas", saved));
    EXPECT_EQ(saved.specials2.bad_pws, 0);
}

TEST_F(LoginEntryTest, SelectingADeletedCharacterRefusesAndStaysOnTheRoster)
{
    char_file_u legolas = make_stored_character("legolas", 45, 5252);
    SET_BIT(legolas.specials2.act, PLR_DELETED);
    ASSERT_TRUE(link_character(legolas));

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_ACCTSLCT);
    EXPECT_EQ(connection.character(), nullptr);
    EXPECT_EQ(connection.descriptor().pos, -1);
    const std::string output = connection.output();
    EXPECT_EQ(position_of(output, "That linked character is deleted and cannot be selected.\n\r"), 0u) << output;
    EXPECT_TRUE(ends_with(output, ROSTER_PROMPT_END)) << output;
}

TEST_F(LoginEntryTest, SelectingACharacterWithUnreadableObjectDataRefusesAndStaysOnTheRoster)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    {
        std::ofstream object_file(account::account_character_object_path(".", ACCOUNT_NAME, "legolas"),
            std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(object_file.is_open());
        object_file << "not object data";
    }

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_ACCTSLCT);
    EXPECT_EQ(connection.character(), nullptr);
    const std::string output = connection.output();
    EXPECT_EQ(position_of(output,
                  "That linked character is missing required object-save data in account storage.\n\r"
                  "Expected JSON object.\n\r"),
        0u)
        << output;
    EXPECT_TRUE(ends_with(output, ROSTER_PROMPT_END)) << output;
}

TEST_F(LoginEntryTest, SelectingACharacterWhoseFileIsDamagedRefusesAndLeavesTheFileAlone)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, "legolas");
    std::ofstream(character_path, std::ios::binary | std::ios::trunc) << "damaged";

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_ACCTSLCT);
    EXPECT_EQ(connection.character(), nullptr);
    EXPECT_EQ(connection.descriptor().pos, -1);
    EXPECT_EQ(top_of_p_table, -1) << "the character must not join the player index";
    const std::string output = connection.output();
    EXPECT_EQ(position_of(output,
                  "That linked character could not be loaded from account storage.\n\r"
                  "Expected JSON object.\n\r"),
        0u)
        << output;
    EXPECT_TRUE(ends_with(output, ROSTER_PROMPT_END)) << output;
    EXPECT_EQ(rots_tests::read_saved_file(character_path), "damaged");
}

TEST_F(LoginEntryTest, ACharacterNotClearedForABannedSiteIsRefusedAndDisconnected)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    ban_list_element site_ban { };
    std::snprintf(site_ban.site, sizeof(site_ban.site), "%s", CONNECTION_HOST);
    site_ban.type = BAN_SELECT;
    // Declared after site_ban, so the ban list is emptied again before site_ban goes.
    const rots_tests::ScopedGlobal<ban_list_element*> banned_site { ban_list, &site_ban };

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_EQ(connection.output(), "Sorry, this character has not been cleared for login from your site!\n\r");
}

TEST_F(LoginEntryTest, ACharacterClearedForABannedSiteIsAdmitted)
{
    char_file_u legolas = make_stored_character("legolas", 45, 5252);
    SET_BIT(legolas.specials2.act, PLR_SITEOK);
    ASSERT_TRUE(link_character(legolas));
    ban_list_element site_ban { };
    std::snprintf(site_ban.site, sizeof(site_ban.site), "%s", CONNECTION_HOST);
    site_ban.type = BAN_SELECT;
    // Declared after site_ban, so the ban list is emptied again before site_ban goes.
    const rots_tests::ScopedGlobal<ban_list_element*> banned_site { ban_list, &site_ban };

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_EQ(connection.output(), std::string(MORTAL_MOTD) + std::string(ACCOUNT_CHARACTER_MENU));
}

TEST_F(LoginEntryTest, WizlockRefusesACharacterBelowTheRestrictionLevelAndDisconnects)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    restrict = 46;

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_EQ(connection.output(),
        "The game is temporarily restricted.\r\nTry again later." + std::string(WIZLOCK_MESSAGE) + "\n\r");
}

TEST_F(LoginEntryTest, WizlockAdmitsACharacterAtTheRestrictionLevel)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    restrict = 45;

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_EQ(connection.output(), std::string(MORTAL_MOTD) + std::string(ACCOUNT_CHARACTER_MENU));
}

TEST_F(LoginEntryTest, SelectingASwitchedImmortalReconnectsToTheOriginalBody)
{
    ASSERT_TRUE(link_character(make_stored_character("gandalf", 95, 9595)));

    // Gandalf's player is switched into a mob; the original body waits in the load room.
    char_data* original_body = create_character_in_game("gandalf", 95, 9595);
    place_in_room(*original_body, LOAD_ROOM_RNUM);
    char_data* mob = create_mob();
    place_in_room(*mob, LOAD_ROOM_RNUM);
    TestConnection switched_connection(CON_PLYNG);
    switched_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    switched_connection.descriptor().character = mob;
    switched_connection.descriptor().original = original_body;
    mob->desc = &switched_connection.descriptor();

    connection.send("gandalf");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), original_body);
    EXPECT_EQ(original_body->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), "Reconnecting to unswitched char.");
    EXPECT_EQ(switched_connection.state(), CON_CLOSE);
    EXPECT_EQ(switched_connection.character(), nullptr);
    EXPECT_EQ(switched_connection.descriptor().original, nullptr);
    EXPECT_EQ(std::string(switched_connection.descriptor().output), "Disconnecting.");
    // The old connection is freed as it closes, so the mob must not still point at it.
    EXPECT_EQ(mob->desc, nullptr);

    // The game leaves the mob in the world; free it here once the old connection let it go.
    if (switched_connection.character() == nullptr) {
        mob->desc = nullptr;
        free_char(mob);
    }
}

// The mob is left without a connection, which a snooper leaving later used to read.
TEST_F(LoginEntryTest, ReconnectingToASwitchedBodyEndsASnoopOfTheMob)
{
    ASSERT_TRUE(link_character(make_stored_character("gandalf", 95, 9595)));
    char_data* original_body = create_character_in_game("gandalf", 95, 9595);
    place_in_room(*original_body, LOAD_ROOM_RNUM);
    char_data* mob = create_mob();
    place_in_room(*mob, LOAD_ROOM_RNUM);
    TestConnection switched_connection(CON_PLYNG);
    switched_connection.descriptor().character = mob;
    switched_connection.descriptor().original = original_body;
    mob->desc = &switched_connection.descriptor();
    TestConnection snooper_connection(CON_PLYNG);
    char_data* snooper = create_character_in_game("elrond", 97, 9797);
    place_in_room(*snooper, LOAD_ROOM_RNUM);
    snooper_connection.descriptor().character = snooper;
    snooper->desc = &snooper_connection.descriptor();
    snooper_connection.descriptor().snoop.snooping = mob;
    switched_connection.descriptor().snoop.snoop_by = snooper;

    connection.send("gandalf");

    ASSERT_EQ(connection.state(), CON_PLYNG);
    ASSERT_EQ(mob->desc, nullptr);
    EXPECT_EQ(snooper_connection.descriptor().snoop.snooping, nullptr);
    EXPECT_EQ(switched_connection.descriptor().snoop.snoop_by, nullptr);
    EXPECT_EQ(snooper_connection.output(), "Your victim is no longer among us.\n\r");
    free_char(mob);
}

TEST_F(LoginEntryTest, ReconnectingToASwitchedBodyRemovesItsLinkDeadConnection)
{
    ASSERT_TRUE(link_character(make_stored_character("gandalf", 95, 9595)));
    char_data* original_body = create_character_in_game("gandalf", 95, 9595);
    place_in_room(*original_body, LOAD_ROOM_RNUM);
    char_data* mob = create_mob();
    place_in_room(*mob, LOAD_ROOM_RNUM);
    // The switched player lost the link: no socket, but the mob keeps the connection.
    descriptor_data* link_dead = nullptr;
    CREATE(link_dead, descriptor_data, 1);
    link_dead->connected = CON_LINKLS;
    link_dead->output = link_dead->small_outbuf;
    link_dead->bufspace = SMALL_BUFSIZE - 1;
    link_dead->character = mob;
    link_dead->original = original_body;
    mob->desc = link_dead;
    const rots_tests::ScopedGlobal<descriptor_data*> connections { descriptor_list, link_dead };

    connection.send("gandalf");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), original_body);
    EXPECT_EQ(mob->desc, nullptr);
    // The game loop closes only connections with a socket, so this one has to go now.
    EXPECT_EQ(descriptor_list, nullptr);

    mob->desc = nullptr;
    free_char(mob);
}

TEST_F(LoginEntryTest, SelectingACharacterRecordsAnIdHigherThanAnyGivenOut)
{
    // Its file could not be read when the game started, and has been repaired since.
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    ASSERT_TRUE(player_id_record::remember(player_id_record::FILE_PATH, 42));
    const rots_tests::ScopedGlobal<long> highest_id { top_idnum, 42 };

    connection.send("legolas");

    ASSERT_EQ(connection.state(), CON_SLCT) << connection.output();
    EXPECT_EQ(player_id_record::recall(player_id_record::FILE_PATH), 5252);
}

TEST_F(LoginEntryTest, SelectingALinkDeadCharacterReconnectsToItsBody)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    // Legolas lost his connection and his body waits, link-dead, in the load room.
    char_data* waiting_body = create_character_in_game("legolas", 45, 5252);
    place_in_room(*waiting_body, LOAD_ROOM_RNUM);

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), waiting_body);
    EXPECT_EQ(waiting_body->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), "Reconnecting.\n\r");
    EXPECT_TRUE(room_holds(LOAD_ROOM_RNUM, waiting_body));
}

TEST_F(LoginEntryTest, SelectingACharacterPlayedElsewhereTakesOverThatBody)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    // Legolas is already playing on another connection.
    TestConnection other_connection(CON_PLYNG);
    other_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    char_data* playing_body = create_character_in_game("legolas", 45, 5252);
    playing_body->desc = &other_connection.descriptor();
    other_connection.descriptor().character = playing_body;
    place_in_room(*playing_body, LOAD_ROOM_RNUM);

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), playing_body);
    EXPECT_EQ(playing_body->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), "You take over your own body, already in use!\n\r");
    EXPECT_EQ(other_connection.state(), CON_CLOSE);
    EXPECT_EQ(other_connection.character(), nullptr);
    EXPECT_EQ(std::string(other_connection.descriptor().output), "This body has been usurped!\n\r");
}

// The replaced connection closes only later in the pulse, when its snooper may have turned to someone
// else: ending the old snoop then left a half of the new one, which outlived the snooper.
TEST_F(LoginEntryTest, TakingOverABodyEndsASnoopOfItAtOnce)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    TestConnection other_connection(CON_PLYNG);
    other_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    char_data* playing_body = create_character_in_game("legolas", 45, 5252);
    playing_body->desc = &other_connection.descriptor();
    other_connection.descriptor().character = playing_body;
    place_in_room(*playing_body, LOAD_ROOM_RNUM);
    TestConnection snooper_connection(CON_PLYNG);
    char_data* snooper = create_character_in_game("elrond", 97, 9797);
    snooper->desc = &snooper_connection.descriptor();
    snooper_connection.descriptor().character = snooper;
    snooper_connection.descriptor().snoop.snooping = playing_body;
    other_connection.descriptor().snoop.snoop_by = snooper;

    connection.send("legolas");

    ASSERT_EQ(connection.character(), playing_body);
    EXPECT_EQ(other_connection.descriptor().snoop.snoop_by, nullptr);
    EXPECT_EQ(snooper_connection.descriptor().snoop.snooping, nullptr);
    EXPECT_EQ(snooper_connection.output(), "Your victim is no longer among us.\n\r");
}

TEST_F(LoginEntryTest, AnImmortalRenamedWhileSwitchedReconnectsToTheOriginalBody)
{
    // The rename moved gandalf's files, but a switched immortal's body has no connection and is not
    // saved, so the file still holds the old name.
    const char_file_u gandalf = make_stored_character("gandalf", 95, 9595);
    ASSERT_TRUE(link_character(gandalf));
    std::string error_message;
    ASSERT_TRUE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "gandalf", "mithrandir",
        CHARACTER_LINKED_AT, nullptr, &error_message))
        << error_message;
    char_data* original_body = create_character_in_game("Mithrandir", 95, 9595);
    place_in_room(*original_body, LOAD_ROOM_RNUM);

    connection.send("mithrandir");

    EXPECT_EQ(connection.state(), CON_PLYNG) << connection.output();
    EXPECT_EQ(connection.character(), original_body);
}

TEST_F(LoginEntryTest, ACharacterWhoseFileHoldsAnOldNameLoadsUnderTheAccountsName)
{
    const char_file_u gandalf = make_stored_character("gandalf", 95, 9595);
    ASSERT_TRUE(link_character(gandalf));
    std::string error_message;
    ASSERT_TRUE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "gandalf", "mithrandir",
        CHARACTER_LINKED_AT, nullptr, &error_message))
        << error_message;

    select_from_roster(connection, "mithrandir");

    EXPECT_STREQ(GET_NAME(connection.character()), "Mithrandir");
    // Saving finds the character by name in the player index, so the index must have the new one.
    EXPECT_EQ(top_of_p_table, 0);
    EXPECT_STRCASEEQ(player_table[0].name, "mithrandir");
    char_file_u saved { };
    ASSERT_TRUE(read_stored_character("mithrandir", saved));
    EXPECT_STREQ(saved.name, "Mithrandir");
}

namespace {

// Legolas, whose files or body change after a connection has selected him. His saved objects carry
// one alias, to tell the saves apart.
class SecondConnectionTest : public LoginEntryTest {
protected:
    void SetUp() override
    {
        LoginEntryTest::SetUp();
        const char_file_u legolas = make_stored_character("legolas", 95, 5252);
        ASSERT_TRUE(link_character(legolas));
        ASSERT_TRUE(save_alias("first"));
    }

    // Saves legolas's objects with one alias, named keyword.
    ::testing::AssertionResult save_alias(const std::string& keyword)
    {
        std::string object_bytes;
        const ::testing::AssertionResult built = build_objects_with_alias(keyword, object_bytes);
        if (!built) {
            return built;
        }

        std::string error_message;
        if (!account::write_account_object_file(".", ACCOUNT_NAME, "legolas", object_bytes, &error_message)) {
            return ::testing::AssertionFailure() << error_message;
        }
        return ::testing::AssertionSuccess();
    }

    // Sets out_object_bytes to an object save holding one alias, named keyword.
    static ::testing::AssertionResult build_objects_with_alias(const std::string& keyword, std::string& out_object_bytes)
    {
        objects_json::ObjectSaveData object_data;
        object_data.rent.rentcode = RENT_CRASH;
        object_data.aliases.push_back({ keyword, "look" });
        std::string error_message;
        if (!objects_json::object_save_data_to_binary(object_data, &out_object_bytes, &error_message)) {
            return ::testing::AssertionFailure() << error_message;
        }
        return ::testing::AssertionSuccess();
    }

    // The keyword of the alias the character entered the game with, or an empty string.
    static std::string loaded_alias(const char_data* character)
    {
        if (character == nullptr || character->specials.alias == nullptr) {
            return { };
        }
        return character->specials.alias->keyword;
    }
};

} // namespace

TEST_F(SecondConnectionTest, ClosingOneAtTheMenuLeavesTheOthersObjectsToLoad)
{
    select_from_roster(connection, "legolas");
    {
        TestConnection other_connection(CON_ACCTSLCT);
        select_from_roster(other_connection, "legolas");
    }

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(loaded_alias(connection.character()), "first");
    EXPECT_EQ(position_of(connection.output(), "Your equipment was lost!"), std::string::npos);
}

// Connections left silent, each holding the character the game gives them at the login prompt.
class IdleConnectionTest : public LoginWorldTest {
protected:
    // Adds a connection in connection_state that sent its last line minutes_ago, on socket when
    // the test reads what it is told.
    void add_connection(int connection_state, int minutes_ago, SocketType socket = NO_SOCKET)
    {
        descriptor_data* connection = nullptr;
        CREATE1(connection, descriptor_data);
        connection->output = connection->small_outbuf;
        connection->bufspace = SMALL_BUFSIZE - 1;
        connection->pos = -1;
        connection->descriptor = socket;
        connection->connected = connection_state;
        connection->last_input_time = time(nullptr) - minutes_ago * 60;
        CREATE(connection->character, struct char_data, 1);
        clear_char(connection->character, MOB_VOID);
        register_pc_char(connection->character);
        connection->character->desc = connection;
        connection->next = descriptor_list;
        descriptor_list = connection;
    }

    // Whether the idle check closes a connection in connection_state, silent for minutes_ago.
    bool is_closed(int connection_state, int minutes_ago)
    {
        add_connection(connection_state, minutes_ago);
        check_pre_login_idle();
        if (descriptor_list == nullptr) {
            return true;
        }
        free_char(descriptor_list->character);
        RELEASE(descriptor_list);
        descriptor_list = nullptr;
        return false;
    }
};

// Such connections took a place each for good, until nobody else could connect.
TEST_F(IdleConnectionTest, SilentConnectionsOutsideTheGameAreClosedAfterFifteenMinutes)
{
    for (const int connection_state : { CON_NME, CON_ACCTPWD, CON_ACCTMENU, CON_ACCTSLCT, CON_SLCT }) {
        EXPECT_FALSE(is_closed(connection_state, 14)) << "connection state " << connection_state;
        EXPECT_TRUE(is_closed(connection_state, 16)) << "connection state " << connection_state;
    }
}

TEST_F(IdleConnectionTest, DisconnectingSomeoneOutsideTheGameRemovesTheConnection)
{
    TestConnection immortal_connection(CON_PLYNG);
    char_data* immortal = create_character_in_game("elrond", 97, 9797);
    immortal->desc = &immortal_connection.descriptor();
    immortal_connection.descriptor().character = immortal;
    for (const int connection_state : { CON_ACCTMENU, CON_SLCT }) {
        add_connection(connection_state, 0);
        descriptor_list->desc_num = 5;
        char number[] = "5";

        do_dc(immortal, number, nullptr, 0, 0);

        ASSERT_EQ(descriptor_list, nullptr) << "connection state " << connection_state;
    }
}

TEST_F(IdleConnectionTest, ASilentConnectionIsToldWhyItIsClosed)
{
    socket_test_support::ScriptedSocket socket;
    add_connection(CON_SLCT, 16, socket.handle());

    check_pre_login_idle();

    EXPECT_EQ(descriptor_list, nullptr);
    EXPECT_EQ(socket.written(), "\n\rNo input for 15 minutes. Closing the connection.\n\r");
}

// Someone whose connection is stuck must not keep their place by it.
TEST_F(IdleConnectionTest, ASilentConnectionThatCannotBeToldIsStillClosed)
{
    socket_test_support::ScriptedSocket socket;
    socket.set_send_buffer_full(true);
    add_connection(CON_SLCT, 16, socket.handle());

    check_pre_login_idle();

    EXPECT_EQ(descriptor_list, nullptr);
}

TEST_F(IdleConnectionTest, ALineRestartsTheFifteenMinutes)
{
    for (const std::string_view typed : { "4\n", "\n" }) {
        socket_test_support::ScriptedSocket socket;
        add_connection(CON_SLCT, 16, socket.handle());
        descriptor_data* menu_connection = descriptor_list;
        socket.queue_input(typed);

        EXPECT_EQ(process_input(menu_connection), 1);
        check_pre_login_idle();

        ASSERT_EQ(descriptor_list, menu_connection) << "closed although a line had just arrived";
        EXPECT_EQ(socket.written(), "");
        clear_queue_after(menu_connection->input, 0);
        free_char(menu_connection->character);
        RELEASE(menu_connection);
        descriptor_list = nullptr;
    }
}

TEST_F(IdleConnectionTest, PlayersInTheGameKeepTheirOwnIdleRules)
{
    for (const int connection_state : { CON_PLYNG, CON_LINKLS }) {
        EXPECT_FALSE(is_closed(connection_state, 60)) << "connection state " << connection_state;
    }
}

TEST_F(SecondConnectionTest, EnteringUsesTheCharacterAsItWasLastSaved)
{
    select_from_roster(connection, "legolas");
    // The same character played on another connection meanwhile, and was saved.
    char_file_u saved { };
    ASSERT_TRUE(read_stored_character("legolas", saved));
    saved.level = 94;
    saved.points.gold = 777;
    saved.points.exp = 123456;
    saved.points.spirit = 55;
    saved.skills[SKILL_KICK] = 40;
    saved.constabilities.str = 17;
    saved.specials2.alignment = -300;
    saved.specials2.mini_level = 9450;
    saved.specials2.act |= PLR_FROZEN;
    saved.specials2.freeze_level = 96;
    saved.specials2.conditions[FULL] = 3;
    std::snprintf(saved.title, sizeof(saved.title), "%s", "the Changed");
    saved.affected[0].type = SPELL_ARMOR;
    saved.affected[0].duration = 12;
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, saved, &error_message)) << error_message;

    connection.send("1");

    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    const char_data* legolas = connection.character();
    EXPECT_EQ(GET_LEVEL(legolas), 94);
    EXPECT_EQ(GET_GOLD(legolas), 777);
    EXPECT_EQ(GET_EXP(legolas), 123456);
    EXPECT_EQ(legolas->points.spirit, 55);
    EXPECT_EQ(legolas->skills[SKILL_KICK], 40);
    EXPECT_EQ(legolas->constabilities.str, 17);
    EXPECT_EQ(legolas->specials2.alignment, -300);
    EXPECT_EQ(legolas->specials2.mini_level, 9450);
    EXPECT_TRUE(PLR_FLAGGED(legolas, PLR_FROZEN));
    EXPECT_EQ(legolas->specials2.freeze_level, 96);
    EXPECT_EQ(legolas->specials2.conditions[FULL], 3);
    EXPECT_STREQ(legolas->player.title, "the Changed");
    ASSERT_NE(legolas->affected, nullptr);
    EXPECT_EQ(legolas->affected->type, SPELL_ARMOR);
}

TEST_F(SecondConnectionTest, EnteringAgainAfterLeavingKeepsWhatIsNeverSaved)
{
    select_from_roster(connection, "legolas");
    connection.send("1");
    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    char_data* playing = connection.character();
    const int number_in_play = playing->abs_number;
    playing->specials.invis_level = 95;
    playing->specials.poofIn = copy_for_game("arrives in a puff of smoke.");
    GET_GOLD(playing) = 500;
    // Leaving the game saves the character and returns the connection to the character menu.
    extract_char(playing);
    ASSERT_EQ(connection.state(), CON_SLCT);

    connection.send("1");

    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    const char_data* entered = connection.character();
    EXPECT_EQ(GET_GOLD(entered), 500);
    EXPECT_EQ(entered->specials.invis_level, 95);
    EXPECT_STREQ(entered->specials.poofIn, "arrives in a puff of smoke.");
    // Looting protection and other records in memory go by this number.
    EXPECT_EQ(entered->abs_number, number_in_play);
    ASSERT_GE(connection.descriptor().pos, 0);
    EXPECT_STRCASEEQ(player_table[connection.descriptor().pos].name, "legolas");
}

// Too many lines waiting at the menu close the connection, so a long stack is left behind.
TEST_F(SecondConnectionTest, LeavingTheGameClearsOnlyAStackTooLongForTheMenu)
{
    struct LeavingCase {
        int lines_waiting;
        int lines_at_the_menu;
    };
    select_from_roster(connection, "legolas");
    for (const LeavingCase& leaving_case : { LeavingCase { 23, 23 }, LeavingCase { 24, 0 } }) {
        SCOPED_TRACE(std::to_string(leaving_case.lines_waiting) + " lines waiting");
        connection.send("1");
        ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
        txt_q& waiting_lines = connection.descriptor().input;
        for (int line_number = 0; line_number < leaving_case.lines_waiting; ++line_number) {
            std::string line = "look";
            write_to_q(line.data(), &waiting_lines);
        }

        extract_char(connection.character());

        ASSERT_EQ(connection.state(), CON_SLCT);
        EXPECT_EQ(waiting_lines.line_count, leaving_case.lines_at_the_menu);
        clear_queue_after(waiting_lines, 0);
    }
}

// Legolas in the game, on a connection of the kind the game makes and frees itself, and Elrond, who
// is on another.
class PlayingConnectionTest : public SecondConnectionTest {
protected:
    void SetUp() override
    {
        SecondConnectionTest::SetUp();
        select_from_roster(connection, "legolas");
        connection.send("1");
        ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
        connection.clear_output();
        CREATE1(m_playing, descriptor_data);
        *m_playing = connection.descriptor();
        connection.descriptor().character = nullptr;
        connection.descriptor().pProtocol = nullptr;
        m_playing->output = m_playing->small_outbuf;
        m_playing->descriptor = m_socket.handle();
        m_playing->desc_num = PLAYING_NUMBER;
        m_legolas = m_playing->character;
        m_legolas->desc = m_playing;
        descriptor_list = m_playing;

        m_elrond = create_character_in_game("elrond", 97, 9797);
        m_elrond->desc = &m_other_connection.descriptor();
        m_other_connection.descriptor().character = m_elrond;
        m_other_connection.descriptor().desc_num = PLAYING_NUMBER + 1;
    }

    void TearDown() override
    {
        // The game has freed the connection when it is not in the list.
        if (descriptor_list == m_playing) {
            if (m_playing->pProtocol != nullptr) {
                ProtocolDestroy(m_playing->pProtocol);
            }
            RELEASE(m_playing);
        }
        descriptor_list = nullptr;
        m_legolas->desc = nullptr;
        free_char(m_legolas);
        SecondConnectionTest::TearDown();
    }

    // Has snooper snoop snooped, as the snoop command does.
    static void start_snoop(char_data* snooper, char_data* snooped)
    {
        snooper->desc->snoop.snooping = snooped;
        snooped->desc->snoop.snoop_by = snooper;
    }

    // Checks that neither connection has any part of a snoop left.
    void expect_no_snoops()
    {
        for (const snoop_data& snoop : { m_playing->snoop, m_other_connection.descriptor().snoop }) {
            EXPECT_EQ(snoop.snooping, nullptr);
            EXPECT_EQ(snoop.snoop_by, nullptr);
        }
    }

    // The number the users command shows for Legolas's connection.
    static constexpr int PLAYING_NUMBER = 5;
    static constexpr const char* SNOOP_ENDED = "Your victim is no longer among us.\n\r";

    socket_test_support::ScriptedSocket m_socket;
    descriptor_data* m_playing = nullptr;
    char_data* m_legolas = nullptr;
    TestConnection m_other_connection { CON_PLYNG };
    char_data* m_elrond = nullptr;
};

TEST_F(PlayingConnectionTest, LosingTheLinkEndsASnoopOfThePlayer)
{
    start_snoop(m_elrond, m_legolas);

    close_socket(m_playing, FALSE);

    ASSERT_EQ(m_playing->connected, CON_LINKLS);
    expect_no_snoops();
    EXPECT_EQ(m_other_connection.output(), SNOOP_ENDED);
}

TEST_F(PlayingConnectionTest, LosingTheLinkEndsASnoopByThePlayer)
{
    start_snoop(m_legolas, m_elrond);

    close_socket(m_playing, FALSE);

    ASSERT_EQ(m_playing->connected, CON_LINKLS);
    expect_no_snoops();
    EXPECT_EQ(m_other_connection.output(), "") << "the snooped player must not be told of the snoop";
}

TEST_F(PlayingConnectionTest, LeavingTheGameEndsASnoopOfThePlayer)
{
    start_snoop(m_elrond, m_legolas);

    extract_char(m_legolas);

    ASSERT_EQ(m_playing->connected, CON_SLCT);
    expect_no_snoops();
    EXPECT_EQ(m_other_connection.output(), SNOOP_ENDED);
}

TEST_F(PlayingConnectionTest, LeavingTheGameEndsASnoopByThePlayer)
{
    start_snoop(m_legolas, m_elrond);

    extract_char(m_legolas);

    ASSERT_EQ(m_playing->connected, CON_SLCT);
    expect_no_snoops();
    EXPECT_EQ(m_other_connection.output(), "") << "the snooped player must not be told of the snoop";
}

// An end of the old snoop that is still there must not take the new one with it.
TEST_F(PlayingConnectionTest, EndingAnOldSnoopLeavesANewOneAlone)
{
    TestConnection third_connection(CON_PLYNG);
    char_data* arwen = create_character_in_game("arwen", 30, 3030);
    arwen->desc = &third_connection.descriptor();
    third_connection.descriptor().character = arwen;
    start_snoop(m_elrond, arwen);

    // Legolas's connection still says Elrond snoops it.
    m_playing->snoop.snoop_by = m_elrond;
    end_snoops(*m_playing);
    EXPECT_EQ(m_playing->snoop.snoop_by, nullptr);

    // It still says that it snoops Arwen.
    m_playing->snoop.snooping = arwen;
    end_snoops(*m_playing);
    EXPECT_EQ(m_playing->snoop.snooping, nullptr);

    EXPECT_EQ(m_other_connection.descriptor().snoop.snooping, arwen);
    EXPECT_EQ(third_connection.descriptor().snoop.snoop_by, m_elrond);
    EXPECT_EQ(m_other_connection.output(), "");
}

// The connection used to be freed while the character in the game still used it.
TEST_F(PlayingConnectionTest, ADisconnectedPlayerIsLeftLinkDead)
{
    char number[] = "5";
    ASSERT_EQ(std::stoi(number), PLAYING_NUMBER);

    do_dc(m_elrond, number, nullptr, 0, 0);

    ASSERT_EQ(descriptor_list, m_playing) << "the character's connection was freed";
    EXPECT_EQ(m_playing->connected, CON_LINKLS);
    EXPECT_EQ(m_playing->descriptor, 0) << "the socket must be closed";
    EXPECT_EQ(m_playing->character, m_legolas);
    EXPECT_EQ(m_legolas->desc, m_playing);
    EXPECT_EQ(m_other_connection.output(), "Connection #5 closed.\n\r");

    // The player comes back as after any lost link.
    connection.descriptor().connected = CON_ACCTSLCT;
    connection.send("legolas");
    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), m_legolas);
    EXPECT_EQ(m_legolas->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), "Reconnecting.\n\r");
    EXPECT_EQ(descriptor_list, nullptr) << "the lost connection is freed as the player returns";
    connection.descriptor().character = nullptr; // TearDown frees him.
}

// Lines are read before the lost connection behind them is noticed, and must not run after it.
TEST_F(SecondConnectionTest, LinesThatArriveWithALostConnectionNeverRun)
{
    select_from_roster(connection, "legolas");
    connection.send("1");
    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    socket_test_support::ScriptedSocket socket;
    descriptor_data& playing = connection.descriptor();
    playing.descriptor = socket.handle();
    // Two whole lines and part of a third, as the network may cut a paste.
    socket.queue_input("north\nnorth\nopen do");
    socket.queue_end_of_file();

    ASSERT_EQ(process_input(&playing), -1) << "the lost connection must be noticed in the same call";
    close_socket(&playing, FALSE);

    EXPECT_EQ(connection.state(), CON_LINKLS);
    EXPECT_EQ(playing.input.line_count, 0);
    EXPECT_EQ(playing.input.head, nullptr);
}

TEST_F(SecondConnectionTest, EnteringAgainEndsHidingAndSneaking)
{
    select_from_roster(connection, "legolas");
    connection.send("1");
    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    char_data* playing = connection.character();
    SET_BIT(playing->specials.affected_by, AFF_HIDE | AFF_SNEAK);
    GET_HIDING(playing) = 40;
    extract_char(playing);
    ASSERT_EQ(connection.state(), CON_SLCT);

    connection.send("1");

    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    EXPECT_FALSE(IS_AFFECTED(connection.character(), AFF_HIDE | AFF_SNEAK));
    EXPECT_EQ(GET_HIDING(connection.character()), 0);
}

TEST_F(SecondConnectionTest, EnteringKeepsNoSensesOfARaceTheCharacterNoLongerIs)
{
    char_file_u legolas = make_stored_character("legolas", 95, 5252);
    legolas.race = RACE_ORC;
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, legolas, &error_message)) << error_message;
    select_from_roster(connection, "legolas");
    ASSERT_TRUE(IS_AFFECTED(connection.character(), AFF_INFRARED));
    legolas.race = RACE_HUMAN;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, legolas, &error_message)) << error_message;

    connection.send("1");

    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    EXPECT_FALSE(IS_AFFECTED(connection.character(), AFF_INFRARED));
}

// Not portable: standard C++ cannot observe a free, so this counts the allocator's bytes in use.
TEST_F(SecondConnectionTest, EnteringAgainGivesBackTheOldAliases)
{
    if (!allocated_bytes()) {
        GTEST_SKIP() << "this allocator cannot report the bytes in use";
    }
    // Far larger than anything else a round could keep.
    constexpr std::size_t ALIAS_LENGTH = 4000;
    // Rounds before measuring, so what the allocator caches or the game allocates once is not counted.
    constexpr int WARM_UP_ROUNDS = 8;
    constexpr int ROUNDS = 16;
    // A quarter of what leaking every round's alias would keep.
    constexpr std::size_t ALLOWED_GROWTH = ROUNDS * ALIAS_LENGTH / 4;
    select_from_roster(connection, "legolas");
    const auto play_and_leave = [this]() -> void {
        connection.send("1");
        ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
        char_data* playing = connection.character();
        ASSERT_NE(playing->specials.alias, nullptr);
        RELEASE(playing->specials.alias->command);
        CREATE(playing->specials.alias->command, char, ALIAS_LENGTH);
        extract_char(playing);
        ASSERT_EQ(connection.state(), CON_SLCT);
        connection.clear_output();
    };
    for (int round = 0; round < WARM_UP_ROUNDS; ++round) {
        ASSERT_NO_FATAL_FAILURE(play_and_leave());
    }
    const std::size_t before = *allocated_bytes();

    for (int round = 0; round < ROUNDS; ++round) {
        ASSERT_NO_FATAL_FAILURE(play_and_leave());
    }

    const std::size_t after = *allocated_bytes();
    EXPECT_LT(after, before + ALLOWED_GROWTH);
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheCharacterWasDeletedMeanwhile)
{
    select_from_roster(connection, "legolas");
    char_file_u saved { };
    ASSERT_TRUE(read_stored_character("legolas", saved));
    saved.specials2.act |= PLR_DELETED;
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, saved, &error_message)) << error_message;

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheSavedCharacterCannotBeRead)
{
    select_from_roster(connection, "legolas");
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, "legolas");
    std::ofstream(character_path) << "damaged";

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringLoadsTheObjectsSavedSinceTheSelection)
{
    select_from_roster(connection, "legolas");
    ASSERT_TRUE(save_alias("second"));

    connection.send("1");

    EXPECT_EQ(loaded_alias(connection.character()), "second");
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheSavedObjectsCannotBeRead)
{
    select_from_roster(connection, "legolas");
    const std::string object_path = account::account_character_object_path(".", ACCOUNT_NAME, "legolas");
    std::ofstream(object_path) << "damaged";

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheCharacterHasLeftTheAccount)
{
    select_from_roster(connection, "legolas");
    std::string error_message;
    ASSERT_TRUE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "legolas", CHARACTER_LINKED_AT, nullptr, &error_message))
        << error_message;

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheNameBelongsToANewCharacter)
{
    // Legolas is deleted and another account makes a character of the same name, with gear.
    select_from_roster(connection, "legolas");
    std::string error_message;
    ASSERT_TRUE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "legolas", CHARACTER_LINKED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::create_account(".", "other", "other@example.com", ACCOUNT_PASSWORD, ACCOUNT_CREATED_AT, nullptr, &error_message))
        << error_message;
    const char_file_u new_legolas = make_stored_character("legolas", 1, 6000);
    ASSERT_TRUE(account::write_account_character_file(".", "other", new_legolas, &error_message)) << error_message;
    ASSERT_TRUE(account::write_default_account_object_file(".", "other", "legolas", &error_message)) << error_message;
    ASSERT_TRUE(account::write_default_account_exploit_file(".", "other", "legolas", &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "other", "legolas", CHARACTER_LINKED_AT, nullptr, &error_message)) << error_message;

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringIsRefusedWhenTheAccountsCharacterIsANewOne)
{
    select_from_roster(connection, "legolas");
    const char_file_u new_legolas = make_stored_character("legolas", 1, 6000);
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, new_legolas, &error_message)) << error_message;

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_FALSE(game_holds(connection.character()));
}

TEST_F(SecondConnectionTest, EnteringLogsThatTheSavedPlayerIdCouldNotBeChecked)
{
    select_from_roster(connection, "legolas");
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, "legolas");
    std::ofstream(character_path, std::ios::trunc) << "damaged";

    testing::internal::CaptureStderr();
    connection.send("1");
    const std::string log_text = testing::internal::GetCapturedStderr();

    EXPECT_NE(position_of(log_text, "SYSERR: could not check the player ID saved for "), std::string::npos) << log_text;
}

TEST_F(SecondConnectionTest, EnteringPrefersTheObjectFileTheLastSaveWrote)
{
    select_from_roster(connection, "legolas");
    std::string object_bytes;
    ASSERT_TRUE(build_objects_with_alias("newest", object_bytes));
    std::error_code error;
    std::filesystem::create_directories("plrobjs/K-O", error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream("plrobjs/K-O/legolas.obj", std::ios::binary) << object_bytes;

    connection.send("1");

    EXPECT_EQ(loaded_alias(connection.character()), "newest");
}

TEST_F(SecondConnectionTest, EnteringEndsASwitchMadeSinceTheSelection)
{
    select_from_roster(connection, "legolas");
    // Legolas entered the game on another connection and switched into a mob.
    char_data* original_body = create_character_in_game("legolas", 95, 5252);
    place_in_room(*original_body, LOAD_ROOM_RNUM);
    char_data* mob = create_mob();
    place_in_room(*mob, LOAD_ROOM_RNUM);
    TestConnection switched_connection(CON_PLYNG);
    switched_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    switched_connection.descriptor().character = mob;
    switched_connection.descriptor().original = original_body;
    mob->desc = &switched_connection.descriptor();

    connection.send("1");

    EXPECT_EQ(connection.character(), original_body);
    EXPECT_EQ(switched_connection.state(), CON_CLOSE);
    // Two connections holding one body would free it twice.
    EXPECT_EQ(switched_connection.descriptor().original, nullptr);
    EXPECT_EQ(mob->desc, nullptr);

    switched_connection.descriptor().character = nullptr;
    switched_connection.descriptor().original = nullptr;
    mob->desc = nullptr;
    free_char(mob);
}

namespace {

// A connection that waits at legolas's character menu and then asks to delete him.
class MenuDeletionTest : public SecondConnectionTest {
protected:
    void SetUp() override
    {
        SecondConnectionTest::SetUp();
        std::string error_message;
        ASSERT_TRUE(account::admin_verify_email(".", ACCOUNT_NAME, "test", ACCOUNT_CREATED_AT, nullptr, &error_message))
            << error_message;
        ASSERT_TRUE(save_legolas(10, 5252, 0));
        select_from_roster(connection, "legolas");
    }

    // Saves legolas with this level, player ID and extra player flags.
    ::testing::AssertionResult save_legolas(int level, long idnum, long flags)
    {
        char_file_u legolas = make_stored_character("legolas", level, idnum);
        legolas.specials2.act |= flags;
        std::string error_message;
        if (!account::write_account_character_file(".", ACCOUNT_NAME, legolas, &error_message)) {
            return ::testing::AssertionFailure() << error_message;
        }
        return ::testing::AssertionSuccess();
    }

    // Goes from the menu choice to the last confirmation.
    void ask_to_delete()
    {
        connection.send("5");
        ASSERT_EQ(connection.state(), CON_ACCTDELCNF1) << connection.output();
        connection.send(ACCOUNT_PASSWORD);
        ASSERT_EQ(connection.state(), CON_DELCNF2) << connection.output();
    }

    // Whether the account still lists legolas.
    static bool still_listed()
    {
        account::AccountData account_data;
        std::string error_message;
        EXPECT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message)) << error_message;
        return account::account_has_character(account_data, "legolas");
    }
};

} // namespace

TEST_F(MenuDeletionTest, DeletesALowLevelCharacter)
{
    ask_to_delete();
    connection.send("yes");

    EXPECT_FALSE(still_listed());
}

TEST_F(MenuDeletionTest, UsesTheLevelTheCharacterHasNow)
{
    ask_to_delete();
    ASSERT_TRUE(save_legolas(30, 5252, 0));

    connection.send("yes");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_NE(position_of(connection.output(), "Please ask an Arata or higher to delete you."), std::string::npos)
        << connection.output();
    EXPECT_TRUE(still_listed());
}

TEST_F(MenuDeletionTest, KeepsACharacterThatWasFrozenMeanwhile)
{
    ask_to_delete();
    ASSERT_TRUE(save_legolas(10, 5252, PLR_FROZEN));

    connection.send("yes");

    EXPECT_NE(position_of(connection.output(), "the ice stops you"), std::string::npos) << connection.output();
    EXPECT_TRUE(still_listed());
}

TEST_F(MenuDeletionTest, NeverDeletesANewCharacterOfTheSameName)
{
    ask_to_delete();
    ASSERT_TRUE(save_legolas(1, 6000, 0));

    connection.send("yes");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_TRUE(still_listed());
}

TEST_F(MenuDeletionTest, ClearsOnlyItsOwnPlayerKillRecords)
{
    // Boromir shares legolas's player ID. The swap puts him first in the player index.
    constexpr int BOROMIR_INDEX = 0;
    const int legolas_index = create_entry("boromir");
    std::swap(player_table[BOROMIR_INDEX], player_table[legolas_index]);
    player_table[BOROMIR_INDEX].idnum = 5252;
    player_table[legolas_index].idnum = 5252;
    for (int index = 0; index <= legolas_index; ++index) {
        player_table[index].rank = PKILL_UNRANKED;
        player_table[index].totalrank = PKILL_UNRANKED;
    }
    PKILL kill { };
    kill.killer = legolas_index;
    kill.victim = BOROMIR_INDEX;
    const rots_tests::ScopedGlobal<PKILL*> only_kill { pkill_tab, &kill };
    const rots_tests::ScopedGlobal<int> one_kill { pkill_tab_len, 1 };
    ask_to_delete();

    connection.send("yes");

    ASSERT_FALSE(still_listed());
    EXPECT_EQ(kill.killer, -1);
    EXPECT_EQ(kill.victim, BOROMIR_INDEX);
}

TEST_F(MenuDeletionTest, AFailedDeletionKeepsTheCharacterAndItsPlayerKillRecords)
{
    const int legolas_index = connection.descriptor().pos;
    ASSERT_GE(legolas_index, 0);
    player_table[legolas_index].rank = PKILL_UNRANKED;
    player_table[legolas_index].totalrank = PKILL_UNRANKED;
    PKILL kill { };
    kill.killer = legolas_index;
    kill.victim = -1;
    const rots_tests::ScopedGlobal<PKILL*> only_kill { pkill_tab, &kill };
    const rots_tests::ScopedGlobal<int> one_kill { pkill_tab_len, 1 };
    // A folder where the deletion sets a file aside, which it cannot replace.
    const std::filesystem::path in_the_way
        = account::account_character_exploits_path(".", ACCOUNT_NAME, "legolas") + ".delete-pending/inside";
    std::error_code error;
    std::filesystem::create_directories(in_the_way, error);
    ASSERT_FALSE(error) << error.message();
    ask_to_delete();

    connection.send("yes");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_NE(position_of(connection.output(), "Character not deleted."), std::string::npos) << connection.output();
    EXPECT_TRUE(still_listed());
    EXPECT_EQ(kill.killer, legolas_index);
    EXPECT_FALSE(PLR_FLAGGED(connection.character(), PLR_DELETED));
}

TEST_F(MenuDeletionTest, SaysTheCharacterWasNotDeletedWhenItCannotBeRead)
{
    ask_to_delete();
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, "legolas");
    std::ofstream(character_path, std::ios::trunc) << "not a character";

    connection.send("yes");

    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_NE(position_of(connection.output(), "could not be loaded, so it has not been deleted."), std::string::npos)
        << connection.output();
    EXPECT_TRUE(still_listed());
}

TEST_F(MenuDeletionTest, NeverDeletesACharacterThatIsInTheGame)
{
    ask_to_delete();
    char_data* playing_body = create_character_in_game("legolas", 10, 5252);
    place_in_room(*playing_body, LOAD_ROOM_RNUM);

    connection.send("yes");

    EXPECT_EQ(connection.state(), CON_SLCT);
    EXPECT_TRUE(still_listed());
    EXPECT_TRUE(game_holds(playing_body));

    world[LOAD_ROOM_RNUM].people = nullptr;
    character_list = nullptr;
    free_char(playing_body);
}

namespace {

// Legolas is saved with the player ID of boromir, who is already in the game.
class SharedPlayerIdTest : public LoginEntryTest {
protected:
    // Boromir's ID, which legolas shares.
    static constexpr long SHARED_ID = 5252;

    void SetUp() override
    {
        LoginEntryTest::SetUp();
        const char_file_u legolas = make_stored_character("legolas", 45, SHARED_ID);
        ASSERT_TRUE(link_character(legolas));
        boromir = create_character_in_game("boromir", 60, SHARED_ID);
        place_in_room(*boromir, LOAD_ROOM_RNUM);
    }

    void TearDown() override
    {
        // First: it takes boromir out of the rooms and the character list, so he can be freed.
        LoginEntryTest::TearDown();
        if (!boromir_has_a_player) {
            free_char(boromir);
        }
    }

    // Puts boromir under the control of player_connection.
    void play_boromir(TestConnection& player_connection)
    {
        player_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
        player_connection.descriptor().character = boromir;
        boromir->desc = &player_connection.descriptor();
        boromir_has_a_player = true;
    }

    // Expects legolas's login to have been turned away without touching boromir.
    void expect_refused()
    {
        EXPECT_EQ(connection.state(), CON_CLOSE);
        EXPECT_NE(connection.character(), boromir);
        EXPECT_EQ(connection.output(), REFUSAL);
    }

    // What the refused login reads.
    static constexpr std::string_view REFUSAL
        = "This character cannot enter the game right now. Please contact an immortal.\n\r";

    // The other player's body, waiting in the load room without a connection.
    char_data* boromir = nullptr;
    // Whether a connection plays boromir, and so has freed him by the end of the test.
    bool boromir_has_a_player = false;
};

} // namespace

TEST_F(SharedPlayerIdTest, ALoginIsRefusedWhileALinkDeadStrangerHasItsId)
{
    connection.send("legolas");

    expect_refused();
    EXPECT_EQ(boromir->desc, nullptr);
    EXPECT_TRUE(room_holds(LOAD_ROOM_RNUM, boromir));
}

TEST_F(SharedPlayerIdTest, ALoginLeavesAStrangerWithItsIdPlaying)
{
    TestConnection boromirs_player(CON_PLYNG);
    play_boromir(boromirs_player);

    connection.send("legolas");

    expect_refused();
    EXPECT_EQ(boromirs_player.state(), CON_PLYNG);
    EXPECT_EQ(boromirs_player.character(), boromir);
    EXPECT_EQ(boromir->desc, &boromirs_player.descriptor());
    EXPECT_EQ(boromirs_player.output(), "");
}

TEST_F(SharedPlayerIdTest, ALoginLeavesAStrangerSwitchedIntoAMobSwitched)
{
    char_data* mob = create_mob();
    place_in_room(*mob, LOAD_ROOM_RNUM);
    TestConnection switched_connection(CON_PLYNG);
    switched_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    switched_connection.descriptor().character = mob;
    switched_connection.descriptor().original = boromir;
    mob->desc = &switched_connection.descriptor();

    connection.send("legolas");

    expect_refused();
    EXPECT_EQ(switched_connection.state(), CON_PLYNG);
    EXPECT_EQ(switched_connection.character(), mob);
    EXPECT_EQ(switched_connection.descriptor().original, boromir);

    // Let the mob go before the connections and rooms are taken down.
    switched_connection.descriptor().character = nullptr;
    switched_connection.descriptor().original = nullptr;
    mob->desc = nullptr;
    free_char(mob);
}

TEST_F(SharedPlayerIdTest, EnteringIsRefusedWhenTheStrangerArrivedAfterTheSelection)
{
    // Boromir is not in the game yet when legolas is selected.
    world[LOAD_ROOM_RNUM].people = nullptr;
    character_list = nullptr;
    select_from_roster(connection, "legolas");
    place_in_room(*boromir, LOAD_ROOM_RNUM);

    connection.send("1");

    EXPECT_NE(connection.character(), boromir);
    EXPECT_EQ(connection.state(), CON_CLOSE);
    EXPECT_NE(position_of(connection.output(), REFUSAL), std::string::npos) << connection.output();
}

TEST_F(SharedPlayerIdTest, TheLogHidesARefusedLoginFromStaffWhoCouldNotSeeIt)
{
    TestConnection watcher(CON_PLYNG);
    char_data* watching_immortal = create_character_in_game("gandalf", 95, 9595);
    watcher.descriptor().character = watching_immortal;
    watching_immortal->desc = &watcher.descriptor();
    SET_BIT(PRF_FLAGS(watching_immortal), PRF_LOG1 | PRF_LOG2);
    world[LOAD_ROOM_RNUM].people = nullptr;
    character_list = nullptr;
    select_from_roster(connection, "legolas");
    place_in_room(*boromir, LOAD_ROOM_RNUM);
    connection.character()->specials.invis_level = 96;
    const rots_tests::ScopedGlobal<descriptor_data*> playing { descriptor_list, &watcher.descriptor() };

    connection.send("1");

    ASSERT_EQ(connection.state(), CON_CLOSE);
    EXPECT_EQ(watcher.output(), "");
}

TEST_F(SharedPlayerIdTest, WhoisNeverAnswersWithASwitchedImmortalsMob)
{
    char_data* mob = create_mob();
    mob->specials2.idnum = SHARED_ID;
    mob->player.short_descr = copy_for_game("legolas");
    TestConnection switched_connection(CON_PLYNG);
    switched_connection.descriptor().character = mob;
    mob->desc = &switched_connection.descriptor();
    const rots_tests::ScopedGlobal<descriptor_data*> playing { descriptor_list, &switched_connection.descriptor() };

    EXPECT_EQ(find_playing_char(SHARED_ID, "legolas"), nullptr);
}

TEST_F(SharedPlayerIdTest, WhoisDescribesTheCharacterItWasAskedAbout)
{
    TestConnection boromirs_player(CON_PLYNG);
    play_boromir(boromirs_player);
    const rots_tests::ScopedGlobal<descriptor_data*> playing { descriptor_list, &boromirs_player.descriptor() };
    const int legolas_index = create_entry("legolas");
    player_table[legolas_index].level = 45;
    player_table[legolas_index].race = RACE_HUMAN;
    player_table[legolas_index].idnum = SHARED_ID;
    char name[] = "legolas";

    do_whois(boromir, name, nullptr, 0, 0);

    const std::string answer = boromirs_player.output();
    EXPECT_NE(position_of(answer, "level 45"), std::string::npos) << answer;
    EXPECT_NE(position_of(answer, "Last seen"), std::string::npos) << answer;
}

TEST_F(SharedPlayerIdTest, ALoginStillJoinsItsOwnBodyWhateverTheNamesCase)
{
    // A renamed character's name starts with a capital; a stored one may not. Boromir is further
    // down the list of characters than legolas's own body.
    char_data* own_body = create_character_in_game("Legolas", 45, SHARED_ID);
    place_in_room(*own_body, LOAD_ROOM_RNUM);

    connection.send("legolas");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), own_body);
    EXPECT_EQ(connection.output(), "Reconnecting.\n\r");
}

TEST_F(LoginEntryTest, EnteringTheGamePutsTheCharacterInItsLoadRoomAndPlaying)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    select_from_roster(connection, "legolas");

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    const char_data* legolas = connection.character();
    ASSERT_NE(legolas, nullptr);
    EXPECT_EQ(legolas->in_room, LOAD_ROOM_RNUM);
    EXPECT_TRUE(room_holds(LOAD_ROOM_RNUM, legolas));
    EXPECT_TRUE(game_holds(legolas));
    EXPECT_EQ(connection.descriptor().prompt_mode, 1);
    EXPECT_NE(connection.descriptor().pProtocol, nullptr);
}

TEST_F(LoginEntryTest, EnteringTheGameAppliesTheAccountPreferences)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    ASSERT_TRUE(set_account_preferences(PRF_COMPACT | PRF_WRAP));
    select_from_roster(connection, "legolas");
    ASSERT_FALSE(PRF_FLAGGED(connection.character(), PRF_COMPACT));
    ASSERT_FALSE(PRF_FLAGGED(connection.character(), PRF_WRAP));

    connection.send("1");

    const char_data* legolas = connection.character();

    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_COMPACT));
    EXPECT_TRUE(PRF_FLAGGED(legolas, PRF_WRAP));
}

TEST_F(LoginEntryTest, EnteringTheGameLoadsTheAliasesSavedWithTheCharactersObjects)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    objects_json::ObjectSaveData object_data;
    object_data.rent.rentcode = RENT_CRASH;
    object_data.aliases.push_back({ "gg", "get all corpse" });
    std::string object_bytes;
    std::string error_message;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(object_data, &object_bytes, &error_message)) << error_message;
    ASSERT_TRUE(account::write_account_object_file(".", ACCOUNT_NAME, "legolas", object_bytes, &error_message))
        << error_message;
    select_from_roster(connection, "legolas");
    ASSERT_EQ(connection.character()->specials.alias, nullptr);

    connection.send("1");

    const alias_list* alias = connection.character()->specials.alias;
    ASSERT_NE(alias, nullptr);
    EXPECT_STREQ(alias->keyword, "gg");
    EXPECT_STREQ(alias->command, "get all corpse");
    EXPECT_EQ(alias->next, nullptr);
}

TEST_F(LoginEntryTest, EnteringTheGameSendsTheArrivalTextAndTheRoomLook)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    select_from_roster(connection, "legolas");

    connection.send("1");

    // The news and mail reports, the welcome, then the room look: the room's name and its exits.
    // The character's preferences leave out the room description.
    EXPECT_EQ(connection.output(),
        "There is no unread news.\n\r"
        "There is no mail for you.\n\r"
        "\n\rHere we go...\n\r"
        "\n\r"
            + std::string(LOAD_ROOM_NAME) + "    Exits are:\n\r");
}

TEST_F(LoginEntryTest, EnteringTheGameSavesThePlayerFile)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    select_from_roster(connection, "legolas");
    char_file_u saved_at_selection { };
    ASSERT_TRUE(read_stored_character("legolas", saved_at_selection));

    connection.send("1");

    // Selection saves the room number; entering saves again with the room's index in the world.
    char_file_u saved_at_entry { };
    ASSERT_TRUE(read_stored_character("legolas", saved_at_entry));
    EXPECT_EQ(saved_at_selection.specials2.load_room, LOAD_ROOM_VNUM);
    EXPECT_EQ(saved_at_entry.specials2.load_room, LOAD_ROOM_RNUM);
}

TEST_F(LoginEntryTest, AFailedCharacterSaveStillSavesItsDisplaySettingsToTheAccount)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    ASSERT_TRUE(set_account_preferences(PRF_COMPACT));
    select_from_roster(connection, "legolas");
    connection.send("1");
    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, "legolas");
    const std::string saved_before = rots_tests::read_saved_file(character_path);
    ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(character_path));
    SET_BIT(PRF_FLAGS(connection.character()), PRF_BRIEF);

    EXPECT_FALSE(save_char(connection.character(), NOWHERE, 0));

    EXPECT_EQ(rots_tests::read_saved_file(character_path), saved_before);
    account::AccountData account_data;
    std::string error_message;
    ASSERT_TRUE(account::read_account_file_uncached(".", ACCOUNT_NAME, &account_data, &error_message)) << error_message;
    EXPECT_EQ(account_data.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT);
}

TEST_F(LoginEntryTest, EnteringTheGameAfterAnotherConnectionUsedTheUnlockReturnsToTheAccountMenu)
{
    std::string error_message;
    ASSERT_TRUE(account::admin_link_character(".", ACCOUNT_NAME, "aragorn", CHARACTER_LINKED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    ASSERT_TRUE(link_character(make_stored_character("boromir", 40, 6262)));

    // Aragorn, below the level that lets an account play two characters, is already playing.
    TestConnection aragorn_connection(CON_PLYNG);
    aragorn_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    char_data* aragorn = create_character_in_game("aragorn", 50, 4242);
    aragorn->desc = &aragorn_connection.descriptor();
    aragorn_connection.descriptor().character = aragorn;
    descriptor_list = &aragorn_connection.descriptor();

    account::AccountData account_data;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message)) << error_message;
    ASSERT_TRUE(grant_account_character_selection_unlock(account_data, &error_message)) << error_message;

    // Two connections select under the one unlock; the first to enter the game uses it.
    TestConnection second_connection(CON_ACCTSLCT);
    select_from_roster(connection, "legolas");
    select_from_roster(second_connection, "boromir");
    connection.send("1");
    ASSERT_EQ(connection.state(), CON_PLYNG) << connection.output();

    second_connection.send("1");

    EXPECT_EQ(second_connection.state(), CON_ACCTMENU);
    EXPECT_EQ(second_connection.character(), nullptr);
    EXPECT_EQ(second_connection.descriptor().pos, -1);
    EXPECT_EQ(second_connection.output(),
        "You are already connected as Aragorn. Reconnect to that character or log out before playing another character.\n\r"
        "\n\rAccount: player@example.com"
        "\n\rLinked characters: 3\n\r"
        "Active character: Aragorn (level 50, playing)\n\r"
        "\n\r"
        "1) List linked characters\n\r"
        "2) Play a linked character\n\r"
        "3) Add an existing character\n\r"
        "4) Create a new character\n\r"
        "5) Reset account password\n\r"
        "0) Log out\n\r"
        "\n\r"
        "Choice: ");

    // Aragorn's connection ends with this test.
    descriptor_list = nullptr;
}

TEST_F(LoginEntryTest, EnteringTheGameWhileTheCharacterPlaysElsewhereTakesOverThatBody)
{
    ASSERT_TRUE(link_character(make_stored_character("legolas", 45, 5252)));
    select_from_roster(connection, "legolas");
    char_data* selected_copy = connection.character();

    // Between the selection and entering, the same character comes into play on another connection.
    TestConnection other_connection(CON_PLYNG);
    other_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    char_data* playing_body = create_character_in_game("legolas", 45, 5252);
    playing_body->desc = &other_connection.descriptor();
    other_connection.descriptor().character = playing_body;
    place_in_room(*playing_body, LOAD_ROOM_RNUM);
    ASSERT_NE(selected_copy, playing_body);

    connection.send("1");

    EXPECT_EQ(connection.state(), CON_PLYNG);
    EXPECT_EQ(connection.character(), playing_body);
    EXPECT_EQ(playing_body->desc, &connection.descriptor());
    EXPECT_EQ(connection.output(), "You take over your own body, already in use!\n\r");
    EXPECT_EQ(other_connection.state(), CON_CLOSE);
    EXPECT_EQ(other_connection.character(), nullptr);
    EXPECT_EQ(std::string(other_connection.descriptor().output), "This body has been usurped!\n\r");
}

TEST_F(LoginEntryTest, LegacyPasswordLoginShowsTheMotdAndTheLegacyMenu)
{
    TestConnection legacy_connection(CON_PWDNRM);
    char_data* gimli = nullptr;
    ASSERT_NO_FATAL_FAILURE(prepare_legacy_password_prompt(legacy_connection, 0, &gimli));

    legacy_connection.send(LEGACY_PASSWORD);

    EXPECT_EQ(legacy_connection.state(), CON_SLCT);
    EXPECT_EQ(legacy_connection.character(), gimli);
    EXPECT_EQ(legacy_connection.output(), std::string(MORTAL_MOTD) + std::string(LEGACY_CHARACTER_MENU));
}

TEST_F(LoginEntryTest, LegacyPasswordLoginReportsFailedLoginsAndSavesThemCleared)
{
    TestConnection legacy_connection(CON_PWDNRM);
    char_data* gimli = nullptr;
    ASSERT_NO_FATAL_FAILURE(prepare_legacy_password_prompt(legacy_connection, 2, &gimli));

    legacy_connection.send(LEGACY_PASSWORD);

    EXPECT_EQ(legacy_connection.state(), CON_SLCT);
    EXPECT_EQ(legacy_connection.output(),
        std::string(MORTAL_MOTD) + "\n\r\n\r2 LOGIN FAILURES SINCE LAST SUCCESSFUL LOGIN.\n\r"
            + std::string(LEGACY_CHARACTER_MENU));
    EXPECT_EQ(gimli->specials2.bad_pws, 0);

    char name[] = "gimli";
    char_file_u saved { };
    ASSERT_GE(load_char(name, &saved), 0);
    EXPECT_EQ(saved.specials2.bad_pws, 0);
}

TEST_F(LoginEntryTest, DeletionWithoutAnAccountClearsTheKillsOfTheConnectionsPlayerIndexEntry)
{
    // Deleted player files go here.
    std::error_code error;
    std::filesystem::create_directories("players/ZZZ", error);
    ASSERT_FALSE(error) << error.message();
    constexpr int BOROMIR_INDEX = 0;
    ASSERT_EQ(create_entry("boromir"), BOROMIR_INDEX);
    TestConnection legacy_connection(CON_DELCNF2);
    char_data* gimli = nullptr;
    ASSERT_NO_FATAL_FAILURE(prepare_legacy_password_prompt(legacy_connection, 0, &gimli));
    const int gimli_index = legacy_connection.descriptor().pos;
    ASSERT_NE(gimli_index, BOROMIR_INDEX);
    gimli->player.level = 10;
    // Creating a character sets the connection's index entry and leaves this one at 0.
    gimli->player_index = 0;
    for (int index = 0; index <= gimli_index; ++index) {
        player_table[index].rank = PKILL_UNRANKED;
        player_table[index].totalrank = PKILL_UNRANKED;
    }
    PKILL kill { };
    kill.killer = gimli_index;
    kill.victim = BOROMIR_INDEX;
    const rots_tests::ScopedGlobal<PKILL*> only_kill { pkill_tab, &kill };
    const rots_tests::ScopedGlobal<int> one_kill { pkill_tab_len, 1 };

    legacy_connection.send("yes");

    EXPECT_NE(position_of(legacy_connection.output(), "deleted!"), std::string::npos) << legacy_connection.output();
    EXPECT_EQ(kill.killer, -1);
    EXPECT_EQ(kill.victim, BOROMIR_INDEX);
}

TEST_F(LoginEntryTest, LegacyPasswordLoginReportsOneFailedLoginInTheSingular)
{
    TestConnection legacy_connection(CON_PWDNRM);
    char_data* gimli = nullptr;
    ASSERT_NO_FATAL_FAILURE(prepare_legacy_password_prompt(legacy_connection, 1, &gimli));

    legacy_connection.send(LEGACY_PASSWORD);

    EXPECT_EQ(legacy_connection.state(), CON_SLCT);
    EXPECT_EQ(legacy_connection.output(),
        std::string(MORTAL_MOTD) + "\n\r\n\r1 LOGIN FAILURE SINCE LAST SUCCESSFUL LOGIN.\n\r"
            + std::string(LEGACY_CHARACTER_MENU));
}
