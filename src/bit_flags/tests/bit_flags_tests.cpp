#include "rots/bit_flags/base_utils.h"
#include "rots/bit_flags/bit_flags.h"
#include <gtest/gtest.h>

TEST(BitFlags, FormatsEachModeAndNamesBitsPastTheTableUndefine)
{
    using rots::bit_flags::FormatMode;
    const char* const names[] = { "first", "\n" };
    EXPECT_EQ(" first UNDEFINE.",
        rots::bit_flags::format_bitflags(0x80000001u, names, FormatMode::INLINE));
    EXPECT_EQ("has the following attributes:\r\nfirst\r\nUNDEFINE",
        rots::bit_flags::format_bitflags(3, names, FormatMode::HEADING_LIST));
    EXPECT_EQ(" first and UNDEFINE.",
        rots::bit_flags::format_bitflags(5, names, FormatMode::WEAR_LIST));
    EXPECT_EQ("<NONE>", rots::bit_flags::format_bitflags(0, names, FormatMode::INLINE));
    EXPECT_EQ("has no additional attributes. ",
        rots::bit_flags::format_bitflags(0, names, FormatMode::HEADING_LIST));
    EXPECT_EQ("has no additional attributes. ",
        rots::bit_flags::format_bitflags(0, names, FormatMode::WEAR_LIST));
}

TEST(BitFlags, IsSetAcceptsAnEmptyMaskAndRejectsAPartialMatch)
{
    EXPECT_TRUE(utils::is_set(1, 0));
    EXPECT_FALSE(utils::is_set(1, 3));
}
