#include "rots/dice/seeded_random_source.h"
#include "rots/dice/stdlib_random_source.h"
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <limits>

TEST(Dice, SeededStreamsAdvanceIndependentlyWithDefinedDrawCounts)
{
    rots::dice::SeededRandomSource first(42);
    rots::dice::SeededRandomSource second(42);
    std::mt19937 expected(42);
    EXPECT_EQ(7, first.next_int(7, 7));
    EXPECT_EQ(0, first.roll_dice(3, 0));
    EXPECT_EQ(0, first.roll_dice(-1, 6));
    const int initial = static_cast<int>(expected() % 9) - 3;
    EXPECT_EQ(initial, first.next_int(5, -3));
    EXPECT_EQ(initial, second.next_int(-3, 5));
    EXPECT_EQ(2, first.roll_dice(2, 1));
    expected.discard(2);
    EXPECT_EQ(static_cast<int>(expected() % 20 + 1), first.next_int(1, 20));
}

TEST(Dice, LegacyRollsFollowTheSharedStreamAndDoNotDrawForEqualEndpoints)
{
    std::srand(9);
    const int first = std::rand();
    const int second = std::rand();
    const int third = std::rand();
    std::srand(9);
    rots::dice::StdlibRandomSource source;
    EXPECT_EQ(4, source.next_int(4, 4));
    EXPECT_EQ(first % 4 + 1, source.next_int(4, 1));
    EXPECT_EQ(second % 6 + third % 6 + 2, source.roll_dice(2, 6));
    std::srand(1);
}

TEST(Dice, FullIntegerIntervalConsumesOneDrawWithoutOverflowingTheWidth)
{
    rots::dice::SeededRandomSource source(42);
    std::mt19937 expected(42);
    constexpr int MINIMUM = std::numeric_limits<int>::min();
    constexpr int MAXIMUM = std::numeric_limits<int>::max();
    const auto offset = static_cast<std::int64_t>(expected());
    EXPECT_EQ(MINIMUM + offset, source.next_int(MINIMUM, MAXIMUM));
    EXPECT_EQ(static_cast<int>(expected() % 6) + 1, source.next_int(1, 6));
}

TEST(Dice, FullIntegerIntervalUsesOneSharedDrawInEitherOrder)
{
    constexpr int MINIMUM = std::numeric_limits<int>::min();
    constexpr int MAXIMUM = std::numeric_limits<int>::max();
    std::srand(42);
    const int first = std::rand();
    const int second = std::rand();
    const int third = std::rand();

    std::srand(42);
    rots::dice::StdlibRandomSource source;
    EXPECT_EQ(MINIMUM + first, source.next_int(MINIMUM, MAXIMUM));
    EXPECT_EQ(MINIMUM + second, source.next_int(MAXIMUM, MINIMUM));
    EXPECT_EQ(third, std::rand());
    std::srand(1);
}

TEST(Dice, AUnitDrawIsOneSharedValueDividedByTheLargest)
{
    std::srand(42);
    const int first = std::rand();
    const int second = std::rand();

    std::srand(42);
    rots::dice::StdlibRandomSource source;
    rots::dice::RandomSource& game_rule_source = source;
    EXPECT_DOUBLE_EQ(first / static_cast<double>(RAND_MAX), game_rule_source.unit());
    EXPECT_EQ(second, std::rand());
    std::srand(1);
}

TEST(Dice, ASeededUnitDrawConsumesOneValueAndStaysBetweenZeroAndOne)
{
    rots::dice::SeededRandomSource source(42);
    std::mt19937 expected(42);
    const double largest = static_cast<double>(std::mt19937::max());
    for (int draw = 0; draw < 1000; ++draw) {
        const double value = source.unit();
        EXPECT_DOUBLE_EQ(expected() / largest, value);
        EXPECT_GE(value, 0.0);
        EXPECT_LE(value, 1.0);
    }
    EXPECT_EQ(static_cast<int>(expected() % 6) + 1, source.next_int(1, 6));
}
