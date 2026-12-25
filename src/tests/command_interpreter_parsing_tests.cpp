#include "../db.h"
#include "rots/typed_commands/input_command_list.h"
#include "../interpre.h"
#include "../structs.h"
#include "../utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

extern command_info cmd_info[];
extern social_messg* soc_mess_list;
extern int social_list_top;
extern int no_specials;

namespace {

// What the last command handler run by command_interpreter received.
struct recorded_command {
    // How many handlers ran since the recording was cleared.
    int calls = 0;
    // The command number the handler was called for.
    int cmd = 0;
    // The subcommand stored with the command being run; for CMD_SOCIAL it is the social's index,
    // which the handler's own subcmd argument does not carry.
    int waiting_subcmd = 0;
    // The argument text the handler was given.
    std::string text;
};

// Written by record_command, which command_info can only hold as a plain function pointer.
recorded_command last_command;

void record_command(char_data* character, char* argument, waiting_type* wait_list, int cmd,
    int subcmd)
{
    (void)character;
    (void)subcmd;
    ++last_command.calls;
    last_command.cmd = cmd;
    last_command.waiting_subcmd = wait_list->subcmd;
    last_command.text = argument;
}

// A word typed as a command, and the command number it must find.
struct typed_word_case {
    // The word as the player types it.
    const char* word;
    // The command number the word must find.
    int number;
};

// The fixture's socials in the sorted order find_action searches: bow, smile, twitch.
char bow_name[] = "bow";
char smile_name[] = "smile";
char twitch_name[] = "twitch";

constexpr int MIDDLE_SOCIAL = 1; // smile
constexpr int TWITCH_SOCIAL = 2;

// Whether an installed command lets a retired character use it.
enum class retired_access {
    // A retired character may use the command.
    ALLOWED,
    // A retired character may not use the command.
    BARRED,
};

} // namespace

// Runs command_interpreter on typed lines against recording handlers and a three-social list,
// so no world or data files load.
class CommandInterpreterParsingTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::copy(cmd_info, cmd_info + MAX_CMD_LIST, saved_commands.begin());
        std::fill(cmd_info, cmd_info + MAX_CMD_LIST, command_info {});

        saved_socials = soc_mess_list;
        saved_social_list_top = social_list_top;
        socials[0].command = bow_name;
        socials[1].command = smile_name;
        socials[2].command = twitch_name;
        soc_mess_list = socials.data();
        social_list_top = static_cast<int>(socials.size()) - 1;

        saved_no_specials = no_specials;
        no_specials = 1;

        clear_char(&character, 0);
        character.player.level = 10;
        GET_POS(&character) = POSITION_STANDING;
        descriptor.output = descriptor.small_outbuf;
        descriptor.connected = CON_PLYNG;
        character.desc = &descriptor;
        clear_output();

        last_command = recorded_command {};
    }

    void TearDown() override
    {
        std::copy(saved_commands.begin(), saved_commands.end(), cmd_info);
        soc_mess_list = saved_socials;
        social_list_top = saved_social_list_top;
        no_specials = saved_no_specials;
    }

    // Makes a command run the recording handler, accepting any text as its target.
    void install(int number, int minimum_level = 0,
        retired_access retired = retired_access::ALLOWED)
    {
        command_info& entry = cmd_info[number];
        entry.command_pointer = record_command;
        entry.minimum_position = POSITION_RESTING;
        entry.minimum_level = static_cast<sh_int>(minimum_level);
        entry.retired_allowed = retired == retired_access::ALLOWED;
        entry.add_target(TAR_IGNORE, TAR_IGNORE);
    }

    // The number of the command named exactly name in the game's command table.
    static int command_number(const char* name)
    {
        const std::size_t name_length = std::strlen(name);
        return old_search_block(name, 0, name_length, const_cast<const char**>(rots::typed_commands::COMMAND_NAMES), 1);
    }

    void allow_shaping_at_immortal_level()
    {
        cmd_info[CMD_SHAPE].minimum_level = LEVEL_IMMORT;
    }

    // Types a line as the character, from a buffer the size callers pass.
    void type(const char* line)
    {
        std::strncpy(line_buffer, line, sizeof(line_buffer) - 1);
        line_buffer[sizeof(line_buffer) - 1] = '\0';
        clear_output();
        last_command = recorded_command {};
        command_interpreter(&character, line_buffer);
    }

    void clear_output()
    {
        descriptor.small_outbuf[0] = '\0';
        descriptor.bufptr = 0;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
    }

    // The text sent to the character since the last clear_output.
    std::string output() const
    {
        return std::string(descriptor.output);
    }

    bool is_hidden() const
    {
        return IS_SET(character.specials.affected_by, AFF_HIDE);
    }

    void expect_unrecognized() const
    {
        EXPECT_EQ(last_command.calls, 0);
        EXPECT_NE(output().find("Unrecognized command."), std::string::npos) << output();
    }

    // Expects no handler ran and the game sent the shaping usage prompt.
    void expect_shape_center() const
    {
        EXPECT_EQ(last_command.calls, 0);
        EXPECT_NE(output().find("Use 'shape <mob|obj|room|script> <number>' to start shaping."),
            std::string::npos)
            << output();
    }

    // The player typing the lines.
    char_data character {};

private:
    // The command table as the rest of the suite expects it, restored after each test.
    std::array<command_info, MAX_CMD_LIST> saved_commands;
    // The socials list find_action searches during a test.
    std::array<social_messg, 3> socials {};
    // The game's socials list, restored after each test.
    social_messg* saved_socials = nullptr;
    // The game's last socials index, restored after each test.
    int saved_social_list_top = -1;
    // The game's specials switch, restored after each test.
    int saved_no_specials = 0;
    // The player's connection; its output buffer holds what the game sent them.
    descriptor_data descriptor {};
    // The typed line as command_interpreter receives it.
    char line_buffer[MAX_INPUT_LENGTH] = "";
};

TEST_F(CommandInterpreterParsingTest, SkipsLeadingSpacesBeforeTheCommandWord)
{
    install(CMD_LOOK);

    type("   look  at sky");

    EXPECT_EQ(last_command.calls, 1);
    EXPECT_EQ(last_command.cmd, CMD_LOOK);
    EXPECT_EQ(last_command.text, "  at sky");
}

TEST_F(CommandInterpreterParsingTest, HandsTheHandlerEverythingAfterTheCommandWord)
{
    install(CMD_LOOK);

    type("look x");

    EXPECT_EQ(last_command.text, " x");
}

TEST_F(CommandInterpreterParsingTest, LowercasesOnlyTheCommandWord)
{
    install(CMD_LOOK);

    type("LOOK X");

    EXPECT_EQ(last_command.cmd, CMD_LOOK);
    EXPECT_EQ(last_command.text, " X");
}

TEST_F(CommandInterpreterParsingTest, MatchesTheFirstCommandInTableOrder)
{
    const int north = command_number("north");
    const int south = command_number("south");
    install(north);
    install(south);

    type("n");
    EXPECT_EQ(last_command.cmd, north);

    type("s");
    EXPECT_EQ(last_command.cmd, south);
}

TEST_F(CommandInterpreterParsingTest, FindsCommandsByTheirFullNamesAtTheirNumbers)
{
    // Commands with no CMD_ constant use the number assign_command_pointers gives them.
    const typed_word_case commands[] = {
        { "north", 1 },
        { "look", CMD_LOOK },
        { "say", CMD_SAY },
        { "quit", CMD_QUIT },
        { "shutdown", 61 },
        { "shape", CMD_SHAPE },
        { "shoot", CMD_SHOOT },
        { "smash", CMD_SMASH },
        { "defend", CMD_DEFEND },
        { "renounce", 247 },
        { "savebench", 249 },
        { "debug", 251 },
        { "vault", 253 },
        { "gameoptions", 254 },
        { "restyle", 255 },
        { "perf", 256 },
    };
    for (const typed_word_case& command : commands) {
        install(command.number);
    }

    for (const typed_word_case& command : commands) {
        type(command.word);
        EXPECT_EQ(last_command.cmd, command.number) << command.word;
    }
}

TEST_F(CommandInterpreterParsingTest, FindsTheFirstOfTheCommandsAnAbbreviationMatches)
{
    // Each word, then the first command it abbreviates; the comment names the later ones.
    const typed_word_case abbreviations[] = {
        { "d", 6 }, // down; drink is 11
        { "qui", 21 }, // qui; quit is 55
        { "pe", 53 }, // petitio; petition is 118
        { "sho", 167 }, // show; shoot is 229
        { "hold", 83 }, // the first of two holds; the second is 84
    };
    const int later_matches[] = { 11, CMD_QUIT, 118, CMD_SHOOT, 84 };
    for (const typed_word_case& abbreviation : abbreviations) {
        install(abbreviation.number);
    }

    for (const int later_match : later_matches) {
        install(later_match);
    }

    for (const typed_word_case& abbreviation : abbreviations) {
        type(abbreviation.word);
        EXPECT_EQ(last_command.cmd, abbreviation.number) << abbreviation.word;
    }
}

TEST_F(CommandInterpreterParsingTest, KeepsAnAccentedByteInTheCommandWord)
{
    install(CMD_LOOK);

    type("look\xE9");

    expect_unrecognized();
}

TEST_F(CommandInterpreterParsingTest, IgnoresABlankLine)
{
    install(CMD_LOOK);

    type("   ");

    EXPECT_EQ(last_command.calls, 0);
    EXPECT_EQ(output(), "");
}

TEST_F(CommandInterpreterParsingTest, DoesNotSkipALeadingTab)
{
    install(CMD_LOOK);

    type("\tlook");

    expect_unrecognized();
}

TEST_F(CommandInterpreterParsingTest, TurnsAQuoteIntoSay)
{
    install(CMD_SAY);

    type("'hello");

    EXPECT_EQ(last_command.cmd, CMD_SAY);
    EXPECT_EQ(last_command.text, " hello");
}

TEST_F(CommandInterpreterParsingTest, TurnsASemicolonIntoWiznet)
{
    install(CMD_WIZNET);

    type(";hi");

    EXPECT_EQ(last_command.cmd, CMD_WIZNET);
    EXPECT_EQ(last_command.text, " hi");
}

TEST_F(CommandInterpreterParsingTest, TurnsACommaIntoEmote)
{
    install(CMD_EMOTE);

    type(",waves");

    EXPECT_EQ(last_command.cmd, CMD_EMOTE);
    EXPECT_EQ(last_command.text, " waves");
}

TEST_F(CommandInterpreterParsingTest, HandsALoneShortcutASingleSpace)
{
    install(CMD_SAY);

    type("'");

    EXPECT_EQ(last_command.cmd, CMD_SAY);
    EXPECT_EQ(last_command.text, " ");
}

TEST_F(CommandInterpreterParsingTest, RunsTheShapeShortcutAtShapeLevel)
{
    allow_shaping_at_immortal_level();
    character.player.level = LEVEL_IMMORT;

    type("/mob 1");

    expect_shape_center();
}

TEST_F(CommandInterpreterParsingTest, TreatsTheShapeShortcutBelowShapeLevelAsAWord)
{
    allow_shaping_at_immortal_level();

    type("/mob");

    expect_unrecognized();
}

TEST_F(CommandInterpreterParsingTest, TreatsTheShapeShortcutWhenRetiredAsAWord)
{
    allow_shaping_at_immortal_level();
    character.player.level = LEVEL_IMMORT;
    SET_BIT(PLR_FLAGS(&character), PLR_RETIRED);

    type("/mob");

    expect_unrecognized();
}

TEST_F(CommandInterpreterParsingTest, SendsAShapingCharactersLineToShapeCenter)
{
    allow_shaping_at_immortal_level();
    character.player.level = LEVEL_IMMORT;
    SET_BIT(PLR_FLAGS(&character), PLR_RETIRED);
    GET_POS(&character) = POSITION_SHAPING;
    install(CMD_LOOK);

    type("  look");

    expect_shape_center();
}

TEST_F(CommandInterpreterParsingTest, FallsBackToSocialsForACommandAboveTheCharactersLevel)
{
    install(command_number("at"), LEVEL_GOD + 1);
    install(CMD_SOCIAL);

    type("at");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
    EXPECT_EQ(last_command.text, "");
}

TEST_F(CommandInterpreterParsingTest, FallsBackToSocialsForACommandARetiredCharacterCannotUse)
{
    install(command_number("smash"), 0, retired_access::BARRED);
    install(CMD_SOCIAL);
    SET_BIT(PLR_FLAGS(&character), PLR_RETIRED);

    type("sm");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
}

TEST_F(CommandInterpreterParsingTest, ReportsAnUnknownWordWithNoSocial)
{
    type("xyzzy");

    expect_unrecognized();
}

TEST_F(CommandInterpreterParsingTest, ReadsTheSocialWordPastFillWords)
{
    install(CMD_SOCIAL);

    type("the smile");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
    EXPECT_EQ(last_command.text, " smile");
}

TEST_F(CommandInterpreterParsingTest, TreatsUppercaseFillWordsAsFillWords)
{
    install(CMD_SOCIAL);

    type("THE TWITCH");

    EXPECT_EQ(last_command.waiting_subcmd, TWITCH_SOCIAL);
}

TEST_F(CommandInterpreterParsingTest, LooksUpASocialAbbreviationWithFindAction)
{
    install(CMD_SOCIAL);

    type("twi");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, TWITCH_SOCIAL);
}

TEST_F(CommandInterpreterParsingTest, PerformsTheMiddleSocialForAFillWordAlone)
{
    install(CMD_SOCIAL);

    type("from");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
}

TEST_F(CommandInterpreterParsingTest, ReadsAQuotedSocialWordAfterAFillWordAsEmpty)
{
    install(CMD_SOCIAL);

    type("the 'bob");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
    EXPECT_EQ(last_command.text, " 'bob");
}

TEST_F(CommandInterpreterParsingTest, PerformsTheMiddleSocialForABareQuotedWord)
{
    install(CMD_SAY, LEVEL_GOD);
    install(CMD_SOCIAL);

    type("''x");

    EXPECT_EQ(last_command.cmd, CMD_SOCIAL);
    EXPECT_EQ(last_command.waiting_subcmd, MIDDLE_SOCIAL);
    EXPECT_EQ(last_command.text, " 'x");
}

TEST_F(CommandInterpreterParsingTest, KeepsAPractiseWithNothingAfterItHidden)
{
    install(CMD_PRACTISE);
    install(CMD_PRACTICE);

    SET_BIT(character.specials.affected_by, AFF_HIDE);
    type("practise");
    EXPECT_EQ(last_command.cmd, CMD_PRACTISE);
    EXPECT_TRUE(is_hidden());

    type("practice");
    EXPECT_EQ(last_command.cmd, CMD_PRACTICE);
    EXPECT_TRUE(is_hidden());
}

TEST_F(CommandInterpreterParsingTest, UnhidesAPractiseWithATrailingSpace)
{
    install(CMD_PRACTISE);
    SET_BIT(character.specials.affected_by, AFF_HIDE);

    type("practise ");

    EXPECT_EQ(last_command.cmd, CMD_PRACTISE);
    EXPECT_FALSE(is_hidden());
}

TEST_F(CommandInterpreterParsingTest, UnhidesForAnOrdinaryCommand)
{
    install(CMD_LOOK);
    SET_BIT(character.specials.affected_by, AFF_HIDE);

    type("look x");

    EXPECT_FALSE(is_hidden());
}

TEST_F(CommandInterpreterParsingTest, HandsOverALineThatFillsTheBuffer)
{
    install(CMD_LOOK);
    const std::string word = "look";
    const std::string tail(MAX_INPUT_LENGTH - 1 - word.size() - 1, 'x');
    const std::string line = word + " " + tail;
    ASSERT_EQ(line.size(), static_cast<std::size_t>(MAX_INPUT_LENGTH - 1));

    type(line.c_str());

    EXPECT_EQ(last_command.text, " " + tail);
}

TEST_F(CommandInterpreterParsingTest, LogsAndIgnoresANullLine)
{
    install(CMD_LOOK);
    testing::internal::CaptureStderr();

    command_interpreter(&character, nullptr);

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(last_command.calls, 0);
    EXPECT_EQ(output(), "");
    EXPECT_NE(logged.find("SYSERR: command_interpreter: called with a null command line"),
        std::string::npos)
        << logged;
}

TEST_F(CommandInterpreterParsingTest, CutsALongerLineToTheBuffer)
{
    install(CMD_LOOK);
    const std::string word = "look";
    const std::string tail(2 * MAX_INPUT_LENGTH, 'x');
    std::string line = word + " " + tail;

    command_interpreter(&character, line.data());

    const std::string expected_tail(MAX_INPUT_LENGTH - 1 - word.size() - 1, 'x');
    EXPECT_EQ(last_command.text, " " + expected_tail);
}
