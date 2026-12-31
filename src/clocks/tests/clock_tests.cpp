#include "rots/clocks/lap_timer.h"
#include "rots/clocks/system_clock.h"
#include <gtest/gtest.h>

#include <type_traits>

using namespace std::chrono_literals;

namespace {
// Advances only when the test supplies a new reading.
class TestClock final : public rots::clocks::Clock {
public:
    std::int64_t now_epoch_seconds() const override { return epoch; }
    std::chrono::steady_clock::time_point steady_now() const override { return instant; }
    std::int64_t epoch = 0; // Independent wall clock.
    std::chrono::steady_clock::time_point instant { }; // Monotonic test reading.
};
} // namespace

static_assert(!std::is_constructible_v<LapTimer, TestClock&&>,
    "LapTimer must not borrow a temporary clock.");

TEST(Clock, LapTimerUsesOnlyElapsedTimeAcrossWallClockJumps)
{
    TestClock source;
    LapTimer timer(source);
    source.epoch = -123;
    source.instant += 250ms;
    EXPECT_FLOAT_EQ(0.25f, timer.get_elapsed_seconds());
    source.epoch = 123;
    EXPECT_FLOAT_EQ(0.0f, timer.get_elapsed_seconds());
}

TEST(Clock, SystemClockFollowsTheHostWallAndSteadyClocks)
{
    rots::clocks::SystemClock clock;
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    EXPECT_GE(clock.steady_now(), start);
    const std::chrono::system_clock::time_point wall_now = std::chrono::system_clock::now();
    const std::chrono::system_clock::duration epoch = wall_now.time_since_epoch();
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(epoch);
    const std::int64_t observed_seconds = clock.now_epoch_seconds();
    EXPECT_GE(observed_seconds, seconds.count() - 2);
    EXPECT_LE(observed_seconds, seconds.count() + 2);
}
