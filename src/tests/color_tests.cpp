#include "../color.h"
#include "rots/typed_commands/input_command_list.h"
#include "../interpre.h"
#include "../structs.h"
#include "../utils.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <cstring>
#include <string>

void clear_char(struct char_data* ch, int mode);
ACMD(do_color);
extern command_info cmd_info[];
void assign_command_pointers(void);
int old_search_block(const char* argument, int begin, unsigned int length, const char** list, int mode);

namespace {

void initialize_player_character(char_data* character)
{
    clear_char(character, MOB_VOID);
    SET_BIT(PRF_FLAGS(character), PRF_COLOR);
}

descriptor_data make_descriptor()
{
    descriptor_data descriptor {};
    descriptor.output = descriptor.small_outbuf;
    descriptor.small_outbuf[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    return descriptor;
}

} // namespace

TEST(Color, RendersLegacyAnsiForegroundSelections)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    set_colornum(&character, COLOR_CHAT, CMAG);

    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_CHAT)), std::string(color_sequence[CMAG]));
}

// Every live setter clamps, but nothing on the parse path does: a hand-edited or corrupt
// character file -- or, now that preferences are account-owned, one bad value in account.json
// copied onto every character on the account -- can carry an ANSI index that is not in
// color_sequence[]. Render nothing rather than whatever follows the table.
TEST(Color, IgnoresOutOfRangeStoredAnsiForegroundValues)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);

    character.profs->color_settings[COLOR_CHAT].foreground.mode = ColorValueMode::ANSI16;
    character.profs->color_settings[COLOR_CHAT].foreground.ansi = 200;
    character.profs->colors[COLOR_CHAT] = CNRM;
    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_CHAT)), std::string(""));

    // The same value reached through the legacy colors[] array, which is a signed char.
    character.profs->color_settings[COLOR_SAY].foreground.mode = ColorValueMode::DEFAULT;
    character.profs->colors[COLOR_SAY] = static_cast<char>(120);
    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_SAY)), std::string(""));

    // A valid index still renders.
    set_colornum(&character, COLOR_TELL, CBWHT);
    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_TELL)), std::string(color_sequence[CBWHT]));
}

TEST(Color, RendersTrueColorForegroundSelections)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    set_truecolor_foreground(&character, COLOR_MAGIC, 180, 80, 255);

    const std::string sequence = get_color_sequence(&character, COLOR_MAGIC);
    EXPECT_NE(sequence.find("\x1B[38;2;180;80;255m"), std::string::npos) << sequence;
}

TEST(Color, RendersTrueColorBackgroundSelectionsAlongsideAnsiForegroundFallback)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    set_colornum(&character, COLOR_WEATHER, CBCYN);
    set_truecolor_background(&character, COLOR_WEATHER, 10, 20, 35);

    const std::string sequence = get_color_sequence(&character, COLOR_WEATHER);
    EXPECT_NE(sequence.find(color_sequence[CBCYN]), std::string::npos) << sequence;
    EXPECT_NE(sequence.find("\x1B[48;2;10;20;35m"), std::string::npos) << sequence;
}

TEST(Color, ClearsBackgroundWithoutAffectingForegroundSelection)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    set_truecolor_foreground(&character, COLOR_MAGIC, 180, 80, 255);
    set_truecolor_background(&character, COLOR_MAGIC, 10, 20, 35);

    clear_color_background(&character, COLOR_MAGIC);

    const std::string sequence = get_color_sequence(&character, COLOR_MAGIC);
    EXPECT_NE(sequence.find("\x1B[38;2;180;80;255m"), std::string::npos) << sequence;
    EXPECT_EQ(sequence.find("\x1B[48;2;10;20;35m"), std::string::npos) << sequence;
}

TEST(Color, MapsKnownTrueColorToNearestAnsiFallback)
{
    EXPECT_EQ(nearest_ansi_color(180, 80, 255), CBMAG);
    EXPECT_EQ(nearest_ansi_color(10, 20, 35), CNRM);
}

TEST(Color, LegacyCommandSyntaxStillSetsAnsiForegroundSelection)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;

    char command[] = "magic bright magenta";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_EQ(get_colornum(&character, COLOR_MAGIC), CBMAG);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.ansi, CBMAG);
    EXPECT_NE(std::string(descriptor.output).find("You colour magic"), std::string::npos);
}

TEST(Color, CommandSupportsTrueColorForegroundRgbSelection)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;

    char command[] = "magic fg rgb 180 80 255";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_EQ(get_colornum(&character, COLOR_MAGIC), CBMAG);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.mode, ColorValueMode::TRUECOLOR);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.red, 180);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.green, 80);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].foreground.blue, 255);
    EXPECT_NE(std::string(descriptor.output).find("#B450FF"), std::string::npos);
}

TEST(Color, CommandSupportsTrueColorBackgroundHexSelection)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;

    char command[] = "weather bg hex #0A1423";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_EQ(character.profs->color_settings[COLOR_WEATHER].background.mode, ColorValueMode::TRUECOLOR);
    EXPECT_EQ(character.profs->color_settings[COLOR_WEATHER].background.ansi, CNRM);
    EXPECT_EQ(character.profs->color_settings[COLOR_WEATHER].background.red, 10);
    EXPECT_EQ(character.profs->color_settings[COLOR_WEATHER].background.green, 20);
    EXPECT_EQ(character.profs->color_settings[COLOR_WEATHER].background.blue, 35);
    EXPECT_NE(std::string(descriptor.output).find("#0A1423"), std::string::npos);
}

TEST(Color, CommandCanClearBackgroundToDefault)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;
    set_truecolor_background(&character, COLOR_MAGIC, 10, 20, 35);

    char command[] = "magic bg default";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].background.mode, ColorValueMode::DEFAULT);
    EXPECT_EQ(character.profs->color_settings[COLOR_MAGIC].background.ansi, CNRM);
    EXPECT_NE(std::string(descriptor.output).find("background"), std::string::npos);
}

TEST(Color, CommandListsStructuredForegroundAndBackgroundSelections)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;
    set_truecolor_foreground(&character, COLOR_MAGIC, 180, 80, 255);
    set_truecolor_background(&character, COLOR_WEATHER, 10, 20, 35);

    char command[] = "";
    do_color(&character, command, nullptr, 0, 0);

    const std::string output = descriptor.output;
    EXPECT_NE(output.find("magic"), std::string::npos);
    EXPECT_NE(output.find("fg #B450FF"), std::string::npos) << output;
    EXPECT_NE(output.find("weather"), std::string::npos);
    EXPECT_NE(output.find("bg #0A1423"), std::string::npos) << output;
}

TEST(Color, CommandRejectsOutOfRangeRgbValues)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;

    char command[] = "magic fg rgb 300 80 255";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_NE(std::string(descriptor.output).find("RGB values must be between 0 and 255"), std::string::npos);
    EXPECT_NE(character.profs->color_settings[COLOR_MAGIC].foreground.mode, ColorValueMode::TRUECOLOR);
}

TEST(Color, InterpreterAcceptsColorAsAliasForColour)
{
    assign_command_pointers();

    char american_spelling[] = "color";
    char british_spelling[] = "colour";
    const int color_command = old_search_block(american_spelling, 0, std::strlen(american_spelling), const_cast<const char**>(rots::typed_commands::COMMAND_NAMES), 0);
    const int colour_command = old_search_block(british_spelling, 0, std::strlen(british_spelling), const_cast<const char**>(rots::typed_commands::COMMAND_NAMES), 0);

    ASSERT_GE(color_command, 0);
    ASSERT_GE(colour_command, 0);
    EXPECT_EQ(cmd_info[color_command].command_pointer, cmd_info[colour_command].command_pointer);
    EXPECT_EQ(cmd_info[color_command].command_pointer, &do_color);
}

TEST(Color, MobSlotIsConfigurableThroughTheCommand)
{
    char_data character {};
    descriptor_data descriptor = make_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);
    character.desc = &descriptor;

    char command[] = "mob bright blue";
    do_color(&character, command, nullptr, 0, 0);

    EXPECT_EQ(get_colornum(&character, COLOR_MOB), CBBLU);
    EXPECT_EQ(character.profs->color_settings[COLOR_MOB].foreground.mode, ColorValueMode::ANSI16);
    EXPECT_NE(std::string(descriptor.output).find("You colour mob"), std::string::npos);
}

TEST(Color, MobSlotStartsNormalUntilTheDefaultSetIsApplied)
{
    char_data character {};
    initialize_player_character(&character);
    ClearedCharacterRelease character_release(&character);

    /* Nothing is stored for the new slot, so existing players see mobiles
     * uncoloured until they ask for a colour. */
    EXPECT_EQ(get_colornum(&character, COLOR_MOB), CNRM);
    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_MOB)), std::string(""));

    set_colors_default(&character);

    EXPECT_EQ(get_colornum(&character, COLOR_MOB), CGRN);
    EXPECT_EQ(get_colornum(&character, COLOR_CHAR), CGRN);
    EXPECT_EQ(std::string(get_color_sequence(&character, COLOR_MOB)), std::string(color_sequence[CGRN]));
}

TEST(Color, MobSlotDoesNotStealTheMagicAbbreviation)
{
    char field[] = "m";

    EXPECT_EQ(old_search_block(field, 0, strlen(field), color_fields, FALSE) - 1, COLOR_MAGIC);
}

TEST(Color, CharacterSlotSelectedForPlayersAndMobSlotForNpcs)
{
    char_data player {};
    char_data mobile {};
    initialize_player_character(&player);
    ClearedCharacterRelease player_release(&player);
    clear_char(&mobile, MOB_VOID);
    ClearedCharacterRelease mobile_release(&mobile);
    SET_BIT(MOB_FLAGS(&mobile), MOB_ISNPC);

    EXPECT_EQ(char_color_slot(&player), COLOR_CHAR);
    EXPECT_EQ(char_color_slot(&mobile), COLOR_MOB);
    EXPECT_EQ(char_color_slot(nullptr), COLOR_CHAR);
}
