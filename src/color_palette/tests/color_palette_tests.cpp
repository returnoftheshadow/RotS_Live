#include "rots/color_palette/color_palette.h"
#include <gtest/gtest.h>

using namespace rots::color_palette;

TEST(ColorPalette, KeepsCallerBuffersIndependentAcrossCapabilities)
{
    std::string first;
    std::string second;
    render_color("r", ColorCapability::ANSI, first);
    render_color("B005", ColorCapability::XTERM, second);
    EXPECT_EQ("\033[0;31m", first);
    EXPECT_EQ("\033[48;5;021m", second);
    render_color("F555", ColorCapability::TRUE_COLOR, first);
    EXPECT_EQ("\033[38;2;255;255;255m", first);
}

TEST(ColorPalette, PlainClearsTheTextAndAnInvalidCodeResetsColor)
{
    std::string text = "earlier text";
    render_color("F555", ColorCapability::PLAIN, text);
    EXPECT_TRUE(text.empty());
    render_color("f006", ColorCapability::ANSI, text);
    EXPECT_EQ("\033[0;00m", text);
}

TEST(ColorPalette, NearestAnsiColorPrefersTheLowestIndexOnATie)
{
    EXPECT_EQ(0, nearest_ansi_color(85, 0, 0));
}

TEST(ColorPalette, BoundsSlotOutputAndResetsInvalidBackground)
{
    ColorSlotData slot;
    slot.foreground = { ColorValueMode::TRUECOLOR, 0, 1, 2, 3 };
    slot.background = { ColorValueMode::ANSI16, 255, 0, 0, 0 };
    const char* palette[15] { };
    char buffer[64];
    render_slot(slot, 0, palette, buffer, sizeof(buffer));
    EXPECT_STREQ("\033[38;2;1;2;3m\033[49m", buffer);
    slot.background.ansi = CBRED;
    render_slot(slot, 0, palette, buffer, sizeof(buffer));
    EXPECT_STREQ("\033[38;2;1;2;3m\033[01m\033[41m", buffer);
    char small[4] = { 'x', 'x', 'x', '!' };
    render_slot(slot, 0, palette, small, 3);
    EXPECT_STREQ("\033[", small);
    EXPECT_EQ('!', small[3]);
}
