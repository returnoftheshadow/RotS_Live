#include "rots/equipment_ratings/swing_speed.h"

#include <gtest/gtest.h>

#include <limits>

using rots::equipment_ratings::combined_swing_speed;
using rots::equipment_ratings::swing_energy;
using rots::equipment_ratings::swing_speed_limit;
using rots::equipment_ratings::weapon_swing_speed;
using rots::equipment_ratings::wielded_swing_speed;
using rots::equipment_ratings::WieldedWeapon;

namespace {

// A 5 lb weapon in one hand of somebody stronger than they are quick.
WieldedWeapon strong_wielder(int bulk)
{
    WieldedWeapon weapon;
    weapon.strength = 20;
    weapon.dexterity = 10;
    weapon.weight = 500;
    weapon.bulk = bulk;
    return weapon;
}

} // namespace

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

TEST(SwingSpeed, BothHandsDoubleTheSpeed)
{
    WieldedWeapon weapon = strong_wielder(3);
    EXPECT_EQ(wielded_swing_speed(weapon), 16666);

    weapon.two_handed = true;
    EXPECT_EQ(wielded_swing_speed(weapon), 33332);
}

TEST(SwingSpeed, DexterityHelpsOnlyWithALightWeaponAndNeverHurts)
{
    EXPECT_EQ(wielded_swing_speed(strong_wielder(3)), 16666) << "low dexterity leaves the speed as it is";

    WieldedWeapon weapon = strong_wielder(3);
    weapon.dexterity = 40;
    // Three fifths of 16666, from strength, and two fifths of 33333, from dexterity.
    EXPECT_EQ(wielded_swing_speed(weapon), 9999 + 13333);

    weapon.bulk = 4;
    EXPECT_EQ(wielded_swing_speed(weapon), 14285) << "bulk 4 is too bulky for dexterity to help";
}

TEST(SwingSpeed, SkillsRaiseTheLimitAndStealthCountsHalf)
{
    EXPECT_EQ(swing_speed_limit(20, 0, 0), 160);
    EXPECT_EQ(swing_speed_limit(20, 90, 0), 220);
    EXPECT_EQ(swing_speed_limit(20, 0, 90), 190);
}

TEST(SwingSpeed, AWeaponThatCannotBeSwungGivesNoEnergy)
{
    EXPECT_EQ(swing_energy(0), 0);
    EXPECT_EQ(swing_energy(-100), 0);
    EXPECT_EQ(swing_energy(-500), 0);
    EXPECT_GT(swing_energy(20408), 0);
}

TEST(SwingSpeed, ShapedLightWeaponDoesNotOverflowWieldedSpeed)
{
    WieldedWeapon weapon;
    weapon.strength = 20;
    weapon.dexterity = 150;
    weapon.weight = 1;
    weapon.bulk = -2;

    // dexterity_speed = 375000000, strength_part / 5 = -20000000, dexterity_part / 5 = 525000000.
    EXPECT_EQ(wielded_swing_speed(weapon), 505000000);
}

TEST(SwingSpeed, ExtremeStrengthClampsWieldedSpeedToIntMax)
{
    WieldedWeapon weapon;
    weapon.strength = 500;
    weapon.dexterity = 10;
    weapon.weight = 1;
    weapon.bulk = -2;
    weapon.two_handed = true;

    EXPECT_EQ(wielded_swing_speed(weapon), std::numeric_limits<int>::max());
}
