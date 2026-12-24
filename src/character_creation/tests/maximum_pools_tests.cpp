#include "rots/character_creation/maximum_pools.h"

#include "rots/class_catalog/race_traits.h"

#include <gtest/gtest.h>

namespace rots::character_creation {
namespace {

    // A level 30 human warrior whose pools are easy to work out by hand.
    PoolSources make_warrior()
    {
        PoolSources sources;
        sources.race = class_catalog::RACE_HUMAN;
        sources.level = 30;
        sources.mini_level = 3000;
        sources.constitution = 15;
        sources.intelligence = 12;
        sources.will = 9;
        sources.base_hit = 20;
        sources.base_mana = 40;
        sources.base_move = 80;
        sources.mage_level = 3;
        sources.ranger_level = 5;
        // Three times 48 is 144, whose square root is 12, so the coefficient is 2400.
        sources.points = { 0, 0, 0, 0, 48 };
        return sources;
    }

    TEST(MaximumPools, AddsUpTheSources)
    {
        const PoolSources warrior = make_warrior();
        const MaximumPools maximums = maximum_pools(warrior);
        // 10 + 30 + 20 * 15 / 20 + 2400 * 35 / 14 * 3000 / 100000
        EXPECT_EQ(maximums.hit, 235);
        EXPECT_EQ(maximums.mana, 40 + 12 + 4 + 6);
        EXPECT_EQ(maximums.move, 80 + 15 + 20 + 5);
    }

    TEST(MaximumPools, HitPointsStopGrowingAtLevelThirty)
    {
        PoolSources sources = make_warrior();
        sources.level = 90;
        sources.mini_level = 9000;
        EXPECT_EQ(maximum_pools(sources).hit, 235);
        sources.level = 29;
        sources.mini_level = 3000;
        EXPECT_EQ(maximum_pools(sources).hit, 234);
    }

    TEST(MaximumPools, DefendersGainATenthBeforeStealthCostsHitPoints)
    {
        PoolSources sources = make_warrior();
        sources.is_defender = true;
        EXPECT_EQ(maximum_pools(sources).hit, 235 + 23);
        sources.stealth_knowledge = 100;
        EXPECT_EQ(maximum_pools(sources).hit, 235 + 23 - 100);
    }

    TEST(MaximumPools, HitPointsNeverFallBelowTen)
    {
        PoolSources sources;
        sources.stealth_knowledge = 255;
        EXPECT_EQ(maximum_pools(sources).hit, 10);
    }

    TEST(MaximumPools, TravellingAndTheRaceAddMovement)
    {
        PoolSources sources = make_warrior();
        sources.travelling_knowledge = 103;
        EXPECT_EQ(maximum_pools(sources).move, 120 + 25);
        sources.race = class_catalog::RACE_BEORNING;
        EXPECT_EQ(maximum_pools(sources).move, 120 + 25 + 50);
    }

} // namespace
} // namespace rots::character_creation
