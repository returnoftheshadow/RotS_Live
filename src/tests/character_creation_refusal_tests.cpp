#include "login_test_fixtures.h"
#include "login_world_test.h"
#include "saved_files.h"
#include "scoped_global.h"
#include "test_connection.h"

#include "account_management.h"
#include "account_management_storage.h"
#include "db.h"
#include "interpre.h"
#include "player_id_record.h"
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
extern struct obj_data* obj_proto;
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
// What a name refused at its confirmation is answered with.
constexpr std::string_view ILLEGAL_NAME = "Illegal name, please try another: ";
// What asks for another name after one refused as soon as it is typed.
constexpr std::string_view NEW_NAME_PROMPT = "\n\rNew character name: ";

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
    const std::string other_account_path = account::account_file_path(".", OTHER_ACCOUNT_EMAIL);
    std::ofstream unreadable_account(other_account_path, std::ios::trunc);
    unreadable_account << "not an account";
    unreadable_account.close();
    ASSERT_TRUE(unreadable_account.good()) << "Could not write " << other_account_path;

    connection.send("y");

    expect_returned_to_account_menu(connection);
    EXPECT_TRUE(contains(connection.output(), "Expected JSON object.")) << connection.output();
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

namespace {

// A file that creating a character writes, and that cannot be written.
struct UnwritableFile {
    // What the test is called for this file.
    const char* kind;
    // Where the account keeps it.
    std::string (*path)();
};

const UnwritableFile UNWRITABLE_FILES[] = {
    { "Character", []() -> std::string { return account::account_character_player_path(".", ACCOUNT_NAME, NEW_NAME); } },
    { "Belongings", []() -> std::string { return account::account_character_object_path(".", ACCOUNT_NAME, NEW_NAME); } },
    { "Account", []() -> std::string { return account::account_file_path(".", ACCOUNT_EMAIL); } },
};

class UnwritableCreationFileTest : public CharacterCreationTest, public ::testing::WithParamInterface<UnwritableFile> {
protected:
    // How many player index entries have the new character's name.
    static int count_index_entries()
    {
        int count = 0;
        for (int index = 0; index <= top_of_p_table; ++index) {
            if (std::string_view(player_table[index].name) == NEW_NAME) {
                ++count;
            }
        }
        return count;
    }
};

// Checks that none of the new character's own files are on disk.
void expect_no_character_files()
{
    for (const std::string& path : { account::account_character_player_path(".", ACCOUNT_NAME, NEW_NAME),
             account::account_character_object_path(".", ACCOUNT_NAME, NEW_NAME),
             account::account_character_exploits_path(".", ACCOUNT_NAME, NEW_NAME) }) {
        std::error_code error;
        EXPECT_FALSE(std::filesystem::exists(path, error)) << path;
    }
}

} // namespace

// The next character of that name takes over the index entry of the one rolled back, and the entry
// made for it stays behind without a file.
TEST_P(UnwritableCreationFileTest, UndoesTheCharacterAndLeavesItsNameFree)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    const std::string blocked_path = GetParam().path();
    ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(blocked_path));

    connection.send("y");

    expect_rolled_back_and_closing(connection);
    expect_no_character_files();
    EXPECT_EQ(count_index_entries(), 1);

    ASSERT_NO_FATAL_FAILURE(rots_tests::unblock_saves_of(blocked_path));
    TestConnection second_connection(CON_ACCTMENU);
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(second_connection, NEW_NAME));
    second_connection.send("y");

    EXPECT_EQ(second_connection.state(), CON_SLCT) << second_connection.output();
    EXPECT_EQ(second_connection.descriptor().pos, connection.descriptor().pos);
    const player_index_element& entry = player_table[second_connection.descriptor().pos];
    EXPECT_EQ(entry.ch_file, account::account_character_player_path(".", ACCOUNT_NAME, NEW_NAME));
    EXPECT_FALSE(IS_SET(entry.flags, PLR_DELETED));
    EXPECT_EQ(count_index_entries(), 2);
    EXPECT_STREQ(player_table[top_of_p_table].ch_file, "");
}

INSTANTIATE_TEST_SUITE_P(CharacterCreation, UnwritableCreationFileTest, ::testing::ValuesIn(UNWRITABLE_FILES),
    [](const ::testing::TestParamInfo<UnwritableFile>& file) -> std::string { return file.param.kind; });

// A leftover old belongings file that cannot be removed would be the new character's.
TEST_F(CharacterCreationTest, AnOldFileThatCannotBeClearedUndoesTheCharacter)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directories(account::legacy_object_file_path(".", NEW_NAME) + "/in-the-way", error))
        << error.message();

    connection.send("y");

    EXPECT_TRUE(contains(connection.output(), "Old files for that name could not be cleared, ")) << connection.output();
    expect_rolled_back_and_closing(connection);
    expect_no_character_files();
}

TEST_F(CharacterCreationTest, APlayerIdThatCannotBeRecordedIsLoggedAndTheCharacterIsCreated)
{
    ASSERT_NO_FATAL_FAILURE(answer_up_to_last_question(connection, NEW_NAME));
    ASSERT_NO_FATAL_FAILURE(rots_tests::block_saves_of(player_id_record::FILE_PATH));

    testing::internal::CaptureStderr();
    connection.send("y");
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(connection.state(), CON_SLCT) << connection.output();
    EXPECT_TRUE(contains(logged, "SYSERR: could not record player ID 1 in ")) << logged;
    EXPECT_EQ(player_id_record::recall(player_id_record::FILE_PATH), 0);
    char_file_u stored_character { };
    ASSERT_TRUE(read_stored_character(NEW_NAME, stored_character));
    EXPECT_EQ(stored_character.specials2.idnum, 1);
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

// A name with a forbidden word in it, and that word.
constexpr char FORBIDDEN_NAME[] = "Gloringdale";
constexpr char FORBIDDEN_WORD[] = "dale";
// What a filler word is refused with.
constexpr char FILLER_WORD_REFUSAL[] = "That word cannot be used as a character name.";
// What a name that is too short or too long is refused with.
constexpr char LENGTH_REFUSAL[] = "Character names must be 3 to 12 letters long.";
// What a name with a forbidden word is refused with, and one a mob or an object answers to.
constexpr char FORBIDDEN_REFUSAL[] = "That name contains a word that is not allowed, or is already used for something in the game.";

// Creation in a game with one mob, a bystander, and one kind of object, a lantern.
class DisallowedNameTest : public CharacterCreationTest {
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(CharacterCreationTest::SetUp());
        ASSERT_NO_FATAL_FAILURE(forbid_word("placeholder"));
        bystander.player.name = bystander_keywords.data();
        lantern.name = lantern_keywords.data();
    }

    // Makes word the only forbidden word. The name checks also skip every other rule without a list.
    static void forbid_word(std::string_view word)
    {
        std::ofstream forbidden_words(XNAME_FILE, std::ios::trunc);
        forbidden_words << word << '\n';
        forbidden_words.close();
        ASSERT_TRUE(forbidden_words.good()) << "Could not write " << XNAME_FILE;
    }

    // Checks that connection, still signed in, can go on to create a character named NEW_NAME.
    static void expect_accepts_another_name(TestConnection& connection)
    {
        connection.send(NEW_NAME);
        EXPECT_EQ(connection.state(), CON_NMECNF) << connection.output();
        connection.send("y");
        EXPECT_EQ(connection.state(), CON_QSEX) << connection.output();
        EXPECT_STREQ(connection.descriptor().account_name, ACCOUNT_NAME);
        ASSERT_NE(connection.character(), nullptr);
        EXPECT_STREQ(GET_NAME(connection.character()), "Legolas");
    }

    // The keywords players know the mob by.
    std::string bystander_keywords { "bystander orc" };
    // The game's only mob prototype.
    char_data bystander { };
    rots_tests::ScopedGlobal<char_data*> only_mob { mob_proto, &bystander };
    // How many mob prototypes the name check reads.
    rots_tests::ScopedGlobal<int> mob_count { top_of_mobt, 1 };
    // The keywords players know the object by.
    std::string lantern_keywords { "lantern brass" };
    // The game's only object prototype.
    obj_data lantern { };
    rots_tests::ScopedGlobal<obj_data*> only_object { obj_proto, &lantern };
    // How many object prototypes the name check reads.
    rots_tests::ScopedGlobal<int> object_count { top_of_objt, 1 };
};

// One name the game does not allow, and why.
struct DisallowedName {
    // What the test is called for this name.
    const char* rule;
    // The name the player types.
    const char* name;
    // What the player reads.
    const char* refusal;
};

// One name for each rule.
constexpr DisallowedName DISALLOWED_NAMES[] = {
    { "FillerWord", "The", FILLER_WORD_REFUSAL },
    { "ForbiddenWord", FORBIDDEN_NAME, FORBIDDEN_REFUSAL },
    { "ReservedWord", "All", FORBIDDEN_REFUSAL },
    { "MobName", "Bystander", FORBIDDEN_REFUSAL },
    { "ObjectName", "Lantern", FORBIDDEN_REFUSAL },
    { "TooShort", "Bo", LENGTH_REFUSAL },
    { "TooLong", "Celebrindalon", LENGTH_REFUSAL },
};

class DisallowedNameRuleTest : public DisallowedNameTest, public ::testing::WithParamInterface<DisallowedName> { };

} // namespace

TEST_P(DisallowedNameRuleTest, IsRefusedAsSoonAsItIsTypedAndNotOfferedForConfirmation)
{
    ASSERT_NO_FATAL_FAILURE(forbid_word(FORBIDDEN_WORD));
    connection.send(CREATE_CHARACTER_CHOICE);

    connection.send(GetParam().name);

    EXPECT_EQ(connection.state(), CON_ACCTNEWCHAR);
    EXPECT_EQ(connection.output(), std::string(GetParam().refusal).append(NEW_NAME_PROMPT));
    expect_accepts_another_name(connection);
}

INSTANTIATE_TEST_SUITE_P(CharacterCreation, DisallowedNameRuleTest, ::testing::ValuesIn(DISALLOWED_NAMES),
    [](const ::testing::TestParamInfo<DisallowedName>& disallowed) -> std::string { return disallowed.param.rule; });

TEST_F(DisallowedNameTest, ANameForbiddenSinceItWasTypedIsRefusedAtItsConfirmationWithoutSigningOut)
{
    ASSERT_NO_FATAL_FAILURE(offer_name(connection, FORBIDDEN_NAME));
    ASSERT_NO_FATAL_FAILURE(forbid_word(FORBIDDEN_WORD));

    connection.send("y");

    EXPECT_EQ(connection.output(), ILLEGAL_NAME);
    EXPECT_EQ(connection.state(), CON_ACCTNEWCHAR);
    expect_accepts_another_name(connection);
}

TEST_F(DisallowedNameTest, ATooLongNameIsRefusedWhenTheForbiddenWordsCannotBeRead)
{
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(XNAME_FILE, error)) << error.message();
    connection.send(CREATE_CHARACTER_CHOICE);

    connection.send("Celebrindalon");

    EXPECT_EQ(connection.state(), CON_ACCTNEWCHAR);
    EXPECT_EQ(connection.output(), std::string(LENGTH_REFUSAL).append(NEW_NAME_PROMPT));
}

// The name check copies the name into a buffer sized for the longest one; an overrun shows only
// under AddressSanitizer.
TEST_F(DisallowedNameTest, TheShortestAndTheLongestNamesAreOfferedForConfirmation)
{
    for (const std::string_view name : { "Bor", "Celebrindalo" }) {
        TestConnection creating_connection(CON_ACCTMENU);
        ASSERT_NO_FATAL_FAILURE(offer_name(creating_connection, name));
        creating_connection.send("y");
        EXPECT_EQ(creating_connection.state(), CON_QSEX) << creating_connection.output();
    }
}
