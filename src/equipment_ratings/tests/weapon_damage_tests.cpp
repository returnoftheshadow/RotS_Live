#include "rots/equipment_ratings/weapon_damage.h"

#include <gtest/gtest.h>

#include <limits>
#include <optional>

namespace rots::equipment_ratings {
namespace {

    constexpr int HIGHEST = std::numeric_limits<int>::max();
    constexpr int LOWEST = std::numeric_limits<int>::min();
    constexpr int PIERCING = 11;
    constexpr int BOW = 13;

    // A level 20 piercing weapon without bonuses.
    WeaponStats make_weapon(int weight, int bulk)
    {
        WeaponStats weapon;
        weapon.bulk = bulk;
        weapon.weapon_type = PIERCING;
        weapon.level = 20;
        weapon.weight = weight;
        return weapon;
    }

    TEST(WeaponDamage, GrowsWithTheWeight)
    {
        EXPECT_EQ(weapon_damage_tenths(make_weapon(1, 3)), 51);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(300, 1)), 60);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(500, 3)), 80);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(2500, 8)), 121);
    }

    TEST(WeaponDamage, BonusesLowerIt)
    {
        WeaponStats weapon = make_weapon(500, 3);
        weapon.offense = 10;
        const std::optional<int> with_offense = weapon_damage_tenths(weapon);
        weapon.offense = 0;
        weapon.parry = 10;
        const std::optional<int> with_parry = weapon_damage_tenths(weapon);
        ASSERT_TRUE(with_offense && with_parry);
        EXPECT_LT(*with_offense, 80);
        EXPECT_LT(*with_parry, 80);
    }

    TEST(WeaponDamage, BowsAddTheirBonusesToAThirdOfTheLevel)
    {
        WeaponStats bow = make_weapon(0, 4);
        bow.weapon_type = BOW;
        bow.offense = 7;
        EXPECT_EQ(weapon_damage_tenths(bow), 6 + 7 + 4);
        bow.offense = HIGHEST;
        EXPECT_EQ(weapon_damage_tenths(bow), std::nullopt);
    }

    TEST(WeaponDamage, AWeaponThatCannotBeSwungHasNone)
    {
        EXPECT_EQ(weapon_damage_tenths(make_weapon(500, -3)), std::nullopt);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(0, 3)), std::nullopt);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(HIGHEST, HIGHEST)), std::nullopt);
        // The swing speed falls to nothing between these weights.
        EXPECT_EQ(weapon_damage_tenths(make_weapon(165016, 3)), 710);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(165017, 3)), std::nullopt);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(90009, 8)), 541);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(90010, 8)), std::nullopt);
    }

    TEST(WeaponDamage, ANegativeSwingSpeedCanStillGiveADamage)
    {
        EXPECT_EQ(weapon_damage_tenths(make_weapon(100, -4)), 33);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(500, -4)), 27);
        // The negative speed cancels the limit's term here, and outweighs it past that.
        EXPECT_EQ(weapon_damage_tenths(make_weapon(1900, -4)), std::nullopt);
        EXPECT_EQ(weapon_damage_tenths(make_weapon(5000, -4)), std::nullopt);
    }

    TEST(WeaponDamage, NumbersTooLargeToMultiplyGiveNone)
    {
        WeaponStats weapon = make_weapon(10, 2);
        weapon.weapon_type = 2;
        weapon.level = LOWEST;
        weapon.offense = LOWEST;
        weapon.parry = HIGHEST;
        EXPECT_EQ(weapon_damage_tenths(weapon), std::nullopt);
    }

} // namespace
} // namespace rots::equipment_ratings
