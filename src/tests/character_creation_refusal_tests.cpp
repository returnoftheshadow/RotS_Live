#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "scoped_global.h"
#include "test_connection.h"

#include "account_management.h"
#include "db.h"
#include "interpre.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

extern struct char_data* mob_proto;
extern int r_mortal_start_room[];
extern long top_idnum;
extern int top_of_mobt;
extern int top_of_objt;

namespace {

using namespace login_tests;

// The name the tests create a character with.
constexpr char NEW_NAME[] = "legolas";
// A second account, for a name that belongs to somebody else's account.
constexpr char OTHER_ACCOUNT_NAME[] = "other";
constexpr char OTHER_ACCOUNT_EMAIL[] = "other@example.com";
// The account menu's choice that creates a character.
constexpr std::string_view CREATE_CHARACTER_CHOICE = "4";
// The class-menu letter of a standard class, and the one that opens the custom class menu.
constexpr std::string_view WARRIOR_CLASS = "w";
constexpr std::string_view CUSTOM_CLASS = "o";
// The answer that finishes a custom class.
constexpr std::string_view FINISH_CUSTOM_CLASS = "=";

// A line only the character menu has.
constexpr std::string_view CHARACTER_MENU_LINE = "1) Enter the game.";
// The last words of the account menu.
constexpr std::string_view ACCOUNT_MENU_PROMPT = "Choice: ";
// What a creation refused at its last step ends with, before the account menu.
constexpr std::string_view CREATION_CANCELLED = "New character creation cancelled.";
// What a creation undone after a storage failure says.
constexpr std::string_view CREATION_ROLLED_BACK = "the new character was rolled back";
// What a refused name is answered with at the name's confirmation.
constexpr std::string_view ILLEGAL_NAME = "Illegal name, please try another: ";

// Whether output holds text.
bool contains(std::string_view output, std::string_view text)
{
    return output.find(text) != std::string_view::npos;
}

// Drives connections through the whole creation dialogue, as a player signed in to the account.
class CharacterCreationTest : public LoginWorldTest {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(LoginWorldTest::SetUp());
        // The game makes the first player in an empty player table an implementor.
        create_entry("firstplayer");
    }

    // Chooses to create a character and answers its name, up to the question confirming the name.
    static void offer_name(TestConnection& connection, std::string_view name)
    {
        connection.send(CREATE_CHARACTER_CHOICE);
        ASSERT_EQ(connection.state(), CON_ACCTNEWCHAR) << connection.output();
        connection.send(name);
        ASSERT_EQ(connection.state(), CON_NMECNF) << connection.output();
    }

    // Answers the creation dialogue for a human named name, up to the class question.
    static void answer_up_to_class_question(TestConnection& connection, std::string_view name)
    {
        ASSERT_NO_FATAL_FAILURE(offer_name(connection, name));
        connection.send("y");
        connection.send("m");
        connection.send("h");
        ASSERT_EQ(connection.state(), CON_QPROF) << connection.output();
    }

    // Answers the creation dialogue for a human warrior named name, up to its last question.
    static void answer_up_to_last_question(TestConnection& connection, std::string_view name)
    {
        ASSERT_NO_FATAL_FAILURE(answer_up_to_class_question(connection, name));
        connection.send(WARRIOR_CLASS);
        connection.send("n");
        ASSERT_EQ(connection.state(), CON_LATIN) << connection.output();
    }

    // Checks that connection was sent back to the account menu, still signed in, with no character.
    static void expect_returned_to_account_menu(TestConnection& connection)
    {
        EXPECT_EQ(connection.state(), CON_ACCTMENU);
        EXPECT_EQ(connection.character(), nullptr);
        EXPECT_EQ(connection.descriptor().pos, -1);
        EXPECT_STREQ(connection.descriptor().account_name, ACCOUNT_NAME);
        EXPECT_TRUE(contains(connection.output(), CREATION_CANCELLED)) << connection.output();
        EXPECT_TRUE(contains(connection.output(), ACCOUNT_MENU_PROMPT)) << connection.output();
        EXPECT_FALSE(contains(connection.output(), CHARACTER_MENU_LINE)) << connection.output();
    }

    // Checks that connection was told its character was undone and is about to be closed, and that
    // neither the player table nor the account still offers the character.
    static void expect_rolled_back_and_closing(TestConnection& connection)
    {
        EXPECT_EQ(connection.state(), CON_CLOSE);
        EXPECT_TRUE(contains(connection.output(), CREATION_ROLLED_BACK)) << connection.output();
        EXPECT_FALSE(contains(connection.output(), CHARACTER_MENU_LINE)) << connection.output();

        const int player_index = connection.descriptor().pos;
        ASSERT_GE(player_index, 0);
        EXPECT_TRUE(IS_SET(player_table[player_index].flags, PLR_DELETED));
        EXPECT_STREQ(player_table[player_index].ch_file, "");
        account::AccountData account_data;
        std::string error_message;
        ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message)) << error_message;
        EXPECT_TRUE(account_data.characters.empty());
    }

    // Puts a folder where the character's exploits file belongs, so the file cannot be written.
    static void block_exploits_file(const char* name)
    {
        std::error_code error;
        std::filesystem::create_directories(account::account_character_exploits_path(".", ACCOUNT_NAME, name), error);
        ASSERT_FALSE(error) << error.message();
    }

    // The room a new human starts in.
    rots_tests::ScopedGlobal<int> human_start_room { r_mortal_start_room[RACE_HUMAN], LOAD_ROOM_RNUM };
    // The highest player ID given out, which each new character raises.
    rots_tests::ScopedGlobal<long> highest_player_id { top_idnum, 0 };
    // The connection creating a character.
    TestConnection connection { CON_ACCTMENU };
};

} // namespace

TEST_F(CharacterCreationTest, TheLastAnswerCreatesTheCharacterAndShowsItsMenu)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));

    connection.send("y");

    EXPECT_EQ(connection.state(), CON_SLCT);
    ASSERT_NE(connection.character(), nullptr);
    EXPECT_TRUE(contains(connection.output(), CHARACTER_MENU_LINE)) << connection.output();
    char_file_u stored_character { };
    EXPECT_TRUE(read_stored_character(NEW_NAME, stored_character));
}

TEST_F(CharacterCreationTest, TheSecondOfTwoConnectionsToFinishOneNameReturnsToTheAccountMenu)
{
    TestConnection faster_connection(CON_ACCTMENU);
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(faster_connection, NEW_NAME));
    faster_connection.send("y");
    ASSERT_EQ(faster_connection.state(), CON_SLCT) << faster_connection.output();

    connection.send("y");

    expect_returned_to_account_menu(connection);
    EXPECT_TRUE(contains(connection.output(), "That character name is already linked to an account."))
        << connection.output();
    EXPECT_EQ(faster_connection.state(), CON_SLCT);
}

TEST_F(CharacterCreationTest, ANameInUseByAnUnlinkedCharacterReturnsToTheAccountMenu)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    const char_file_u unlinked_character = make_stored_character(NEW_NAME, 30, 7070);
    std::string error_message;
    ASSERT_TRUE(account::write_account_character_file(".", ACCOUNT_NAME, unlinked_character, &error_message))
        << error_message;
    const int player_index = create_entry(NEW_NAME);
    const std::string character_path = account::account_character_player_path(".", ACCOUNT_NAME, NEW_NAME);
    std::snprintf(player_table[player_index].ch_file, sizeof(player_table[player_index].ch_file), "%s",
        character_path.c_str());

    connection.send("y");

    expect_returned_to_account_menu(connection);
    EXPECT_TRUE(contains(connection.output(), "That character already exists.")) << connection.output();
}

TEST_F(CharacterCreationTest, AnUnreadableAccountDuringTheNameCheckReturnsToTheAccountMenu)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", OTHER_ACCOUNT_NAME, OTHER_ACCOUNT_EMAIL, ACCOUNT_PASSWORD,
        ACCOUNT_CREATED_AT, nullptr, &error_message))
        << error_message;
    std::ofstream(account::account_file_path(".", OTHER_ACCOUNT_EMAIL), std::ios::trunc) << "not an account";

    connection.send("y");

    expect_returned_to_account_menu(connection);
}

TEST_F(CharacterCreationTest, AnotherCharacterNowPlayingReturnsToTheAccountMenu)
{
    ASSERT_TRUE(link_character(make_stored_character("aragorn", 50, 4242)));
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    TestConnection playing_connection(CON_PLYNG);
    playing_connection.descriptor().descriptor = OTHER_PLAYER_SOCKET;
    char_data* playing_character = create_character_in_game("aragorn", 50, 4242);
    playing_character->desc = &playing_connection.descriptor();
    playing_connection.descriptor().character = playing_character;
    const rots_tests::ScopedGlobal<descriptor_data*> playing { descriptor_list, &playing_connection.descriptor() };

    connection.send("y");

    expect_returned_to_account_menu(connection);
    EXPECT_TRUE(contains(connection.output(), "You are already connected as Aragorn.")) << connection.output();
}

TEST_F(CharacterCreationTest, AnAccountThatCannotBeReloadedReturnsToTheEmailPrompt)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    std::error_code error;
    std::filesystem::remove_all("accounts", error);
    ASSERT_FALSE(error) << error.message();

    connection.send("y");

    EXPECT_EQ(connection.state(), CON_NME);
    EXPECT_EQ(connection.character(), nullptr);
    EXPECT_STREQ(connection.descriptor().account_name, "");
    EXPECT_TRUE(contains(connection.output(), "Account email: ")) << connection.output();
    EXPECT_FALSE(contains(connection.output(), CHARACTER_MENU_LINE)) << connection.output();
}

TEST_F(CharacterCreationTest, AStorageFailureClosesTheConnection)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    ASSERT_NO_FATAL_FAILURE(block_exploits_file(NEW_NAME));

    connection.send("y");

    expect_rolled_back_and_closing(connection);
}

// An account that already has a colour scheme is not asked the last questions, so the class
// answer finishes the character.
TEST_F(CharacterCreationTest, AStandardClassThatFinishesCreationKeepsTheStateOfARefusal)
{
    ASSERT_TRUE(set_account_preferences(PRF_LATIN1));
    ASSERT_NO_FATAL_FAILURE(answer_up_to_class_question(connection, NEW_NAME));
    ASSERT_NO_FATAL_FAILURE(block_exploits_file(NEW_NAME));

    connection.send(WARRIOR_CLASS);

    expect_rolled_back_and_closing(connection);
}

TEST_F(CharacterCreationTest, ACustomClassThatFinishesCreationKeepsTheStateOfARefusal)
{
    ASSERT_TRUE(set_account_preferences(PRF_LATIN1));
    TestConnection faster_connection(CON_ACCTMENU);
    ASSERT_NO_FATAL_FAILURE(answer_up_to_class_question(connection, NEW_NAME));
    ASSERT_NO_FATAL_FAILURE(answer_up_to_class_question(faster_connection, NEW_NAME));
    connection.send(CUSTOM_CLASS);
    ASSERT_EQ(connection.state(), CON_CREATE) << connection.output();
    faster_connection.send(WARRIOR_CLASS);
    ASSERT_EQ(faster_connection.state(), CON_SLCT) << faster_connection.output();

    connection.send(FINISH_CUSTOM_CLASS);

    expect_returned_to_account_menu(connection);
}

namespace {

// One name the game refuses once the player has confirmed it.
struct RefusedName {
    // What the test is called for this name.
    const char* reason;
    // The name the player types.
    const char* name;
};

// A filler word, a name holding a forbidden word, and a mob's name.
constexpr RefusedName REFUSED_NAMES[] = {
    { "FillerWord", "The" },
    { "ForbiddenWord", "Gloringdale" },
    { "MobName", "Bystander" },
};

// Creation in a game whose forbidden words include "dale" and whose only mob is a bystander.
class RefusedNameTest : public CharacterCreationTest, public ::testing::WithParamInterface<RefusedName> {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(CharacterCreationTest::SetUp());
        std::ofstream forbidden_words(XNAME_FILE);
        forbidden_words << "dale\n";
        ASSERT_TRUE(forbidden_words.good()) << "Could not write " << XNAME_FILE;
        bystander.player.name = bystander_keywords.data();
    }

    // The keywords players know the mob by.
    std::string bystander_keywords { "bystander orc" };
    // The game's only mob prototype.
    char_data bystander { };
    rots_tests::ScopedGlobal<char_data*> only_mob { mob_proto, &bystander };
    // How many prototypes the name check reads.
    rots_tests::ScopedGlobal<int> mob_count { top_of_mobt, 1 };
    // No object prototypes, whose names are refused too.
    rots_tests::ScopedGlobal<int> no_objects { top_of_objt, 0 };
};

} // namespace

TEST_P(RefusedNameTest, IsFollowedByAnotherNameWithoutSigningOut)
{
    ASSERT_NO_FATAL_FAILURE(offer_name(connection, GetParam().name));

    connection.send("y");

    EXPECT_EQ(connection.output(), ILLEGAL_NAME);
    EXPECT_EQ(connection.state(), CON_ACCTNEWCHAR);
    EXPECT_STREQ(connection.descriptor().account_name, ACCOUNT_NAME);

    connection.send(NEW_NAME);
    EXPECT_EQ(connection.state(), CON_NMECNF) << connection.output();
    connection.send("y");
    EXPECT_EQ(connection.state(), CON_QSEX) << connection.output();
    EXPECT_STREQ(connection.descriptor().account_name, ACCOUNT_NAME);
    ASSERT_NE(connection.character(), nullptr);
    EXPECT_STREQ(GET_NAME(connection.character()), "Legolas");
}

INSTANTIATE_TEST_SUITE_P(CharacterCreation, RefusedNameTest, ::testing::ValuesIn(REFUSED_NAMES),
    [](const ::testing::TestParamInfo<RefusedName>& refused_name) -> std::string { return refused_name.param.reason; });
