#include "rots/character_creation/experience.h"

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace rots::character_creation {
namespace {

    TEST(Experience, GrowsWithTheSquareOfTheLevel)
    {
        EXPECT_EQ(xp_to_level(0), 0);
        EXPECT_EQ(xp_to_level(1), 1500);
        EXPECT_EQ(xp_to_level(30), 1'350'000);
        EXPECT_EQ(xp_to_level(-5), 37'500);
    }

    TEST(Experience, StopsAtTheLargestInt)
    {
        constexpr int HIGHEST = std::numeric_limits<int>::max();
        EXPECT_EQ(xp_to_level(1196), 2'145'624'000);
        constexpr std::array<int, 5> OVERFLOW_LEVELS
            = { 1197, 10000, HIGHEST, -1197, std::numeric_limits<int>::min() };
        for (const int level : OVERFLOW_LEVELS) {
            EXPECT_EQ(xp_to_level(level), HIGHEST) << level;
        }
    }

} // namespace
} // namespace rots::character_creation
