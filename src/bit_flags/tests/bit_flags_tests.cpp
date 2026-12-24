#include "rots/bit_flags/base_utils.h"
#include "rots/bit_flags/bit_flags.h"
#include <gtest/gtest.h>

TEST(BitFlags, FormatsEachModeAndNamesBitsPastTheTableUndefine)
{
    const char* const names[] = { "first", "\n" };
    EXPECT_EQ(" first UNDEFINE.", rots::bit_flags::format_bitflags(0x80000001u, names, 0));
    EXPECT_EQ("has the following attributes:\r\nfirst\r\nUNDEFINE",
        rots::bit_flags::format_bitflags(3, names, 1));
    EXPECT_EQ(" first and UNDEFINE.", rots::bit_flags::format_bitflags(5, names, 2));
}

TEST(BitFlags, IsSetAcceptsAnEmptyMaskAndRejectsAPartialMatch)
{
    EXPECT_TRUE(utils::is_set(1, 0));
    EXPECT_FALSE(utils::is_set(1, 3));
}
