#include "rots/character_creation/practice_sessions.h"

#include <gtest/gtest.h>

namespace rots::character_creation {
namespace {

    TEST(PracticeSessions, EveryoneStartsWithTen)
    {
        EXPECT_EQ(earned_practice_sessions(0, 25), 10);
    }

    TEST(PracticeSessions, EachLevelAddsThreeAndAShareOfLearning)
    {
        EXPECT_EQ(earned_practice_sessions(1, 4), 13);
        EXPECT_EQ(earned_practice_sessions(1, 5), 14);
        // The share is taken over all levels together: 10 * 11 / 5 is 22, not 10 * 2.
        EXPECT_EQ(earned_practice_sessions(10, 11), 10 + 30 + 22);
        EXPECT_EQ(earned_practice_sessions(30, 25), 250);
    }

} // namespace
} // namespace rots::character_creation
