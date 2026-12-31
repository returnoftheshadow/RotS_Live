#include "rots/equipment_ratings/swing_speed.h"

#include <gtest/gtest.h>

#include <cstdint>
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

TEST(SwingSpeed, WeaponSwingSpeedClampsOutsideIntRange)
{
    EXPECT_EQ(weapon_swing_speed(900, 1, -2), std::numeric_limits<int>::max());
    EXPECT_EQ(weapon_swing_speed(-900, 1, -2), std::numeric_limits<int>::min());
}

TEST(SwingSpeed, CombinedSpeedHandlesLargeNullSpeedWithoutOverflowOrZeroDivide)
{
    // 65536 * 65536 wraps to 0 in 32-bit int; 65537 * 65537 wraps to 131073 (so 1000000 / 37 = 27027).
    EXPECT_EQ(combined_swing_speed(33333, 65536), 33333);
    EXPECT_EQ(combined_swing_speed(33333, 65537), 33333);
}

TEST(SwingSpeed, WieldedSpeedClampsExtremeAbilitiesAtLightAndMaxDexterityBulk)
{
    constexpr int INT_MAX_VALUE = std::numeric_limits<int>::max();
    constexpr int INT_MIN_VALUE = std::numeric_limits<int>::min();

    WieldedWeapon light_max;
    light_max.strength = INT_MAX_VALUE;
    light_max.dexterity = INT_MAX_VALUE;
    light_max.weight = 1;
    light_max.bulk = -2;
    EXPECT_EQ(wielded_swing_speed(light_max), INT_MAX_VALUE);

    WieldedWeapon light_min;
    light_min.strength = INT_MIN_VALUE;
    light_min.dexterity = INT_MIN_VALUE;
    light_min.weight = 1;
    light_min.bulk = -2;
    EXPECT_EQ(wielded_swing_speed(light_min), INT_MIN_VALUE);

    WieldedWeapon max_dexterity_bulk_max;
    max_dexterity_bulk_max.strength = INT_MAX_VALUE;
    max_dexterity_bulk_max.dexterity = INT_MAX_VALUE;
    max_dexterity_bulk_max.weight = 1;
    max_dexterity_bulk_max.bulk = 3;
    EXPECT_EQ(wielded_swing_speed(max_dexterity_bulk_max), INT_MAX_VALUE);

    WieldedWeapon max_dexterity_bulk_min;
    max_dexterity_bulk_min.strength = INT_MIN_VALUE;
    max_dexterity_bulk_min.dexterity = INT_MIN_VALUE;
    max_dexterity_bulk_min.weight = 1;
    max_dexterity_bulk_min.bulk = 3;
    EXPECT_EQ(wielded_swing_speed(max_dexterity_bulk_min), INT_MIN_VALUE);

    // At bulk -2, the negative strength term flips positive in the blend, exceeding speed.
    WieldedWeapon light_min_strength_zero_dexterity;
    light_min_strength_zero_dexterity.strength = INT_MIN_VALUE;
    light_min_strength_zero_dexterity.dexterity = 0;
    light_min_strength_zero_dexterity.weight = 1;
    light_min_strength_zero_dexterity.bulk = -2;
    EXPECT_EQ(wielded_swing_speed(light_min_strength_zero_dexterity), INT_MAX_VALUE);
}

TEST(SwingSpeed, SwingEnergyMatchesSquareRootReferenceValues)
{
    // Matches doubled_square_root_coefficient(303/678/714) / 20 = 3481/20, 5207/20, 5344/20.
    EXPECT_EQ(swing_energy(30300), 174);
    EXPECT_EQ(swing_energy(67800), 260);
    EXPECT_EQ(swing_energy(71400), 267);
}

TEST(SwingSpeed, SwingEnergyRoundsDownTenTimesSquareRootOfHundreds)
{
    const auto expect_rounded_down = [](std::int64_t hundreds) -> void {
        const std::int64_t energy = swing_energy(static_cast<int>(hundreds * 100));
        EXPECT_LE(energy * energy, hundreds * 100) << hundreds;
        EXPECT_GT((energy + 1) * (energy + 1), hundreds * 100) << hundreds;
    };

    for (std::int64_t hundreds = 0; hundreds <= 10000; ++hundreds) {
        expect_rounded_down(hundreds);
    }

    // Rounding is hardest beside a perfect square; 4634^2 * 100 stays below INT_MAX.
    constexpr std::int64_t LARGEST_ROOT = 4634;
    for (std::int64_t root = 101; root <= LARGEST_ROOT; ++root) {
        expect_rounded_down(root * root - 1);
        expect_rounded_down(root * root);
        expect_rounded_down(root * root + 1);
    }
    constexpr std::int64_t MAX_HUNDREDS = std::numeric_limits<int>::max() / 100;
    expect_rounded_down(MAX_HUNDREDS);
}
