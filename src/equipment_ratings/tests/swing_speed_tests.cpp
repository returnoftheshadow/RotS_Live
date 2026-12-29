#include "rots/equipment_ratings/swing_speed.h"

#include <gtest/gtest.h>

using rots::equipment_ratings::combined_swing_speed;
using rots::equipment_ratings::weapon_swing_speed;

TEST(SwingSpeed, FallsAsWeightAndBulkRise)
{
    EXPECT_EQ(weapon_swing_speed(40, 500, 3), 33333);
    EXPECT_EQ(weapon_swing_speed(40, 1000, 3), 16666);
    EXPECT_EQ(weapon_swing_speed(40, 500, 7), 20000);
}

TEST(SwingSpeed, CombinedSpeedAddsTheSlownessOfWeaponAndWielder)
{
    // 1000000 / 33333 = 30 and 1000000 / (225 * 225) = 19, so 1000000 / 49.
    EXPECT_EQ(combined_swing_speed(33333, 225), 20408);
}

TEST(SwingSpeed, IsZeroWhenWeightAndBulkLeaveNothingToSwing)
{
    EXPECT_EQ(weapon_swing_speed(20, 500, -3), 0) << "bulk -3 cancels the weight";
    EXPECT_EQ(weapon_swing_speed(20, 0, 3), 0) << "no weight";
}

TEST(SwingSpeed, KeepsItsSignWhenWeightTimesBulkIsAboveAnInt)
{
    EXPECT_EQ(weapon_swing_speed(2000000000, 1000000000, 7), 500000);
}

TEST(SwingSpeed, CombinedSpeedIsZeroWhenEitherInputIsZero)
{
    EXPECT_EQ(combined_swing_speed(0, 225), 0);
    EXPECT_EQ(combined_swing_speed(52000, 0), 0);
}

TEST(SwingSpeed, CombinedSpeedIsZeroWhenTheTermsCancel)
{
    // Terms cancel at 19: 1000000 / -52000 = -19 and 1000000 / (225 * 225) = 19.
    EXPECT_EQ(combined_swing_speed(-52000, 225), 0);
}
