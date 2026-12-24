#include "../utils.h"
#include "test_random_utils.h"
#include <gtest/gtest.h>
#include <cstdlib>

TEST(TestRandomUtils, WrapsQueuedDoubleRolls)
{
    clear_test_random_values();
    push_test_random_value(0.25);

    EXPECT_DOUBLE_EQ(number(), 0.25);

    clear_test_random_values();
}

TEST(TestRandomUtils, WrapsQueuedIntegerRollsUsingScaledRange)
{
    clear_test_random_values();
    push_test_random_value(0.60);

    EXPECT_EQ(number(10, 14), 13);

    clear_test_random_values();
}

TEST(TestRandomUtils, LegacyDiceAndDoubleScalingBypassTheIntegerAndUnitQueues)
{
    clear_test_random_values();
    push_test_random_value(0.75);
    std::srand(73);
    const double scaled = std::rand() / static_cast<double>(RAND_MAX) * 5;
    const double offset = std::rand() / static_cast<double>(RAND_MAX) * 7 + 3;
    std::rand();
    std::rand();
    const int following = std::rand();

    std::srand(73);
    EXPECT_DOUBLE_EQ(scaled, number(5.0));
    EXPECT_DOUBLE_EQ(offset, number_d(7, 3));
    EXPECT_EQ(2, dice(2, 1));
    EXPECT_EQ(0, dice(0, 6));
    testing::internal::CaptureStderr();
    EXPECT_EQ(0, dice(3, 0));
    const std::string diagnostic = testing::internal::GetCapturedStderr();
    constexpr const char* message = "Dice rolled with size < 1!";
    EXPECT_NE(std::string::npos, diagnostic.find(message));
    EXPECT_EQ(diagnostic.find(message), diagnostic.rfind(message));
    EXPECT_EQ(following, std::rand());
    EXPECT_DOUBLE_EQ(0.75, number());
    std::srand(1);
    clear_test_random_values();
}
