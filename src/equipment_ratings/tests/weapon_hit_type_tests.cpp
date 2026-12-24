#include "rots/equipment_ratings/weapon_hit_type.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace rots::equipment_ratings {
namespace {

    TEST(WeaponHitType, FollowsTheWeaponType)
    {
        EXPECT_EQ(weapon_hit_type(0), HIT_WHIP);
        EXPECT_EQ(weapon_hit_type(2), HIT_WHIP);
        EXPECT_EQ(weapon_hit_type(3), HIT_SLASH);
        EXPECT_EQ(weapon_hit_type(5), HIT_FLAIL);
        EXPECT_EQ(weapon_hit_type(6), HIT_CRUSH);
        EXPECT_EQ(weapon_hit_type(9), HIT_CLEAVE);
        EXPECT_EQ(weapon_hit_type(10), HIT_SPEAR);
        EXPECT_EQ(weapon_hit_type(11), HIT_PIERCE);
        EXPECT_EQ(weapon_hit_type(12), HIT_SMITE);
        EXPECT_EQ(weapon_hit_type(13), HIT_BLUDGEON);
        EXPECT_EQ(weapon_hit_type(14), HIT_BLUDGEON);
    }

    TEST(WeaponHitType, AnUnknownTypeIsAPlainHit)
    {
        constexpr std::array<int, 4> UNKNOWN_TYPES = { -1, 15, std::numeric_limits<int>::min(),
            std::numeric_limits<int>::max() };
        for (const int weapon_type : UNKNOWN_TYPES) {
            EXPECT_EQ(weapon_hit_type(weapon_type), HIT_PLAIN) << weapon_type;
        }
    }

} // namespace
} // namespace rots::equipment_ratings
