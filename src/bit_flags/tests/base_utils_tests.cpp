#include "rots/bit_flags/base_utils.h"

#include <gtest/gtest.h>

namespace {

constexpr long LOW_BIT = 1L << 0;
constexpr long HIGH_BIT = 1L << 27;

} // namespace

TEST(BaseUtilsBits, SetBitTurnsTheBitOnInTheCallersVariable)
{
    long flags = LOW_BIT;

    utils::set_bit(flags, HIGH_BIT);

    EXPECT_EQ(flags, LOW_BIT | HIGH_BIT);
}

TEST(BaseUtilsBits, RemoveBitTurnsOnlyThatBitOffInTheCallersVariable)
{
    long flags = LOW_BIT | HIGH_BIT;

    utils::remove_bit(flags, HIGH_BIT);

    EXPECT_EQ(flags, LOW_BIT);
}

TEST(BaseUtilsBits, ToggleBitFlipsTheBitInTheCallersVariableEachCall)
{
    long flags = LOW_BIT;

    utils::toggle_bit(flags, HIGH_BIT);
    EXPECT_EQ(flags, LOW_BIT | HIGH_BIT);

    utils::toggle_bit(flags, HIGH_BIT);
    EXPECT_EQ(flags, LOW_BIT);
}

TEST(BaseUtilsBits, IsSetReportsWhetherEveryRequestedBitIsOn)
{
    const long flags = LOW_BIT | HIGH_BIT;

    EXPECT_TRUE(utils::is_set(flags, HIGH_BIT));
    EXPECT_TRUE(utils::is_set(flags, LOW_BIT | HIGH_BIT));
    EXPECT_FALSE(utils::is_set(LOW_BIT, HIGH_BIT));
    EXPECT_FALSE(utils::is_set(LOW_BIT, LOW_BIT | HIGH_BIT));
}
