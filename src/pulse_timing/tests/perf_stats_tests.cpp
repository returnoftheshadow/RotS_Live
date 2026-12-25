#include "rots/pulse_timing/perf_stats.h"

#include <array>
#include <cstdint>
#include <ctime>
#include <gtest/gtest.h>

using namespace rots::pulse_timing;

namespace {
constexpr std::int64_t MS = 1000;

// A pulse of total_us with no steps and no processor time.
PulseSample pulse_of(std::int64_t total_us)
{
    PulseSample sample { };
    sample.total_us = total_us;
    return sample;
}

// Adds count pulses of total_us each to window.
void add_pulses(PerfWindow& window, int count, std::int64_t total_us)
{
    for (int pulse_index = 0; pulse_index < count; ++pulse_index) {
        window.add(pulse_of(total_us), 0);
    }
}
} // namespace

TEST(PerfWindow, EmptyWindowIsAllZero)
{
    PerfWindow window;

    EXPECT_EQ(window.pulses(), 0u);
    EXPECT_EQ(window.slow(), 0u);
    EXPECT_EQ(window.behind(), 0u);
    EXPECT_EQ(window.average_us(), 0);
    EXPECT_EQ(window.worst_us(), 0);
    EXPECT_EQ(window.worst_when(), 0);
    EXPECT_EQ(window.percentile_99_us(), 0);
    EXPECT_EQ(window.step_average_us(PerfStep::AUTOSAVE), 0);
    EXPECT_EQ(window.step_worst_us(PerfStep::AUTOSAVE), 0);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::AUTOSAVE));
}

TEST(PerfWindow, AverageAndWorst)
{
    PerfWindow window;

    window.add(pulse_of(2 * MS), 10);
    window.add(pulse_of(4 * MS), 20);
    window.add(pulse_of(182 * MS), 30);

    EXPECT_EQ(window.pulses(), 3u);
    EXPECT_EQ(window.average_us(), 3 * MS) << "Expected the slow pulse to be left out.";
    EXPECT_EQ(window.slow_total_us(), 182 * MS);
    EXPECT_EQ(window.worst_us(), 182 * MS);
    EXPECT_EQ(window.worst_when(), 30);
}

TEST(PerfWindow, SlowStartsAtExactlyTheSlowMark)
{
    PerfWindow window;

    window.add(pulse_of(99999), 0);
    EXPECT_EQ(window.slow(), 0u);
    window.add(pulse_of(100000), 0);
    EXPECT_EQ(window.slow(), 1u);
}

TEST(PerfWindow, BehindStartsJustPastTheWholePulse)
{
    PerfWindow window;

    window.add(pulse_of(250000), 0);
    EXPECT_EQ(window.behind(), 0u);
    window.add(pulse_of(250001), 0);
    EXPECT_EQ(window.behind(), 1u);
}

TEST(PerfWindow, NinetyNinePercentIgnoresTheSlowestHundredth)
{
    PerfWindow window;

    add_pulses(window, 990, 3 * MS);
    add_pulses(window, 10, 50 * MS);

    EXPECT_EQ(window.percentile_99_us(), 3100);
}

TEST(PerfWindow, NinetyNinePercentReachesMoreThanAHundredthOfSlowPulses)
{
    PerfWindow window;

    add_pulses(window, 980, 3 * MS);
    add_pulses(window, 20, 50 * MS);

    EXPECT_EQ(window.percentile_99_us(), 50 * MS);
}

TEST(PerfWindow, NinetyNinePercentIsInTenthsOfAMillisecondBelowTen)
{
    PerfWindow lower_window;
    PerfWindow higher_window;

    add_pulses(lower_window, 100, 2700);
    add_pulses(lower_window, 1, 200 * MS);
    add_pulses(higher_window, 100, 3200);
    add_pulses(higher_window, 1, 200 * MS);

    EXPECT_EQ(lower_window.percentile_99_us(), 2800);
    EXPECT_EQ(higher_window.percentile_99_us(), 3300);
}

TEST(PerfWindow, NinetyNinePercentIsInWholeMillisecondsFromTen)
{
    PerfWindow just_under;
    PerfWindow at_ten;
    PerfWindow at_limit;

    const std::array<PerfWindow*, 3> windows = { &just_under, &at_ten, &at_limit };
    for (PerfWindow* window : windows) {
        add_pulses(*window, 1, 251 * MS);
    }
    add_pulses(just_under, 100, 9950);
    add_pulses(at_ten, 100, 10 * MS);
    add_pulses(at_limit, 100, 250 * MS);

    EXPECT_EQ(just_under.percentile_99_us(), 10 * MS);
    EXPECT_EQ(at_ten.percentile_99_us(), 11 * MS);
    EXPECT_EQ(at_limit.percentile_99_us(), 251 * MS);
}

TEST(PerfWindow, NinetyNinePercentIsNeverAboveTheWorstTime)
{
    PerfWindow window;

    add_pulses(window, 100, 26400);
    add_pulses(window, 100, 2650);

    EXPECT_EQ(window.percentile_99_us(), 26400);
}

TEST(PerfWindow, NinetyNinePercentPastTheTableIsTheWorstTime)
{
    PerfWindow window;

    add_pulses(window, 100, 4000 * MS);

    EXPECT_EQ(window.percentile_99_us(), 4000 * MS);
}

TEST(PerfWindow, StepAverageCountsOnlyPulsesItRan)
{
    PerfWindow window;
    const std::size_t autosave = static_cast<std::size_t>(PerfStep::AUTOSAVE);
    add_pulses(window, 99, 2 * MS);

    PulseSample sample = pulse_of(42 * MS);
    sample.step_us[autosave] = 40 * MS;
    sample.step_ran[autosave] = true;
    window.add(sample, 0);

    EXPECT_TRUE(window.step_ever_ran(PerfStep::AUTOSAVE));
    EXPECT_EQ(window.step_average_us(PerfStep::AUTOSAVE), 40 * MS);
    EXPECT_EQ(window.step_worst_us(PerfStep::AUTOSAVE), 40 * MS);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::MOBS));
}

TEST(PerfWindow, ASlowPulseIsLeftOutOfItsStepsAverageButNotItsWorst)
{
    PerfWindow window;
    const int zones = static_cast<int>(PerfStep::ZONES);
    PulseSample sample = pulse_of(3 * MS);
    sample.step_us[zones] = 2 * MS;
    sample.step_ran[zones] = true;
    window.add(sample, 0);
    sample.total_us = PERF_SLOW_US;
    sample.step_us[zones] = 99 * MS;
    window.add(sample, 0);

    EXPECT_EQ(window.step_average_us(PerfStep::ZONES), 2 * MS);
    EXPECT_EQ(window.step_runs(PerfStep::ZONES), 1u);
    EXPECT_EQ(window.step_worst_us(PerfStep::ZONES), 99 * MS);
}

TEST(PerfWindow, AStepSeenOnlyInSlowPulsesRanButHasNoAverage)
{
    PerfWindow window;
    const int zones = static_cast<int>(PerfStep::ZONES);
    PulseSample sample = pulse_of(200 * MS);
    sample.step_us[zones] = 199 * MS;
    sample.step_ran[zones] = true;
    window.add(sample, 0);

    EXPECT_TRUE(window.step_ever_ran(PerfStep::ZONES));
    EXPECT_EQ(window.step_average_us(PerfStep::ZONES), 0);
    EXPECT_EQ(window.step_runs(PerfStep::ZONES), 0u);
    EXPECT_EQ(window.average_us(), 0);
}

TEST(PerfWindow, LateStartsAreCountedApart)
{
    PerfWindow window;
    window.add_late(300 * MS);
    window.add_late(150 * MS);

    EXPECT_EQ(window.late(), 2u);
    EXPECT_EQ(window.late_worst_us(), 300 * MS);
    EXPECT_EQ(window.pulses(), 0u);
}

TEST(PerfWindow, NegativeTimesCountAsZero)
{
    PerfWindow window;
    PulseSample sample = pulse_of(-5 * MS);
    sample.step_us[0] = -5 * MS;
    sample.step_ran[0] = true;

    window.add(sample, 0);

    EXPECT_EQ(window.pulses(), 1u);
    EXPECT_EQ(window.average_us(), 0);
    EXPECT_EQ(window.percentile_99_us(), 0);
    EXPECT_EQ(window.step_average_us(PerfStep::CONNECTIONS), 0);
}

TEST(PerfWindow, BadStepReturnsZero)
{
    PerfWindow window;
    add_pulses(window, 1, 5 * MS);

    constexpr std::array<PerfStep, 3> BAD_STEPS = {
        PerfStep::COUNT, static_cast<PerfStep>(-1), static_cast<PerfStep>(9999)
    };
    for (const PerfStep bad_step : BAD_STEPS) {
        EXPECT_EQ(window.step_average_us(bad_step), 0);
        EXPECT_EQ(window.step_worst_us(bad_step), 0);
        EXPECT_FALSE(window.step_ever_ran(bad_step));
    }
}

TEST(PerfWindow, AHangIsCountedApartFromEveryOtherNumber)
{
    PerfWindow window;
    add_pulses(window, 100, 3 * MS);
    PulseSample hang = pulse_of(7200 * MS);
    hang.step_us[static_cast<std::size_t>(PerfStep::MOBS)] = 7190 * MS;
    hang.step_ran[static_cast<std::size_t>(PerfStep::MOBS)] = true;

    window.add(hang, 50);

    EXPECT_EQ(window.hangs(), 1u);
    EXPECT_EQ(window.longest_hang_us(), 7200 * MS);
    EXPECT_EQ(window.longest_hang_when(), 50);
    EXPECT_EQ(window.pulses(), 100u);
    EXPECT_EQ(window.average_us(), 3 * MS);
    EXPECT_EQ(window.worst_us(), 3 * MS);
    EXPECT_EQ(window.percentile_99_us(), 3 * MS);
    EXPECT_EQ(window.slow(), 0u);
    EXPECT_EQ(window.behind(), 0u);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::MOBS));
}

TEST(PerfWindow, AHangStartsAtExactlyTheHangMark)
{
    PerfWindow window;

    window.add(pulse_of(PERF_HANG_US - 1), 0);
    EXPECT_EQ(window.hangs(), 0u);
    EXPECT_EQ(window.behind(), 1u);
    window.add(pulse_of(PERF_HANG_US), 0);
    EXPECT_EQ(window.hangs(), 1u);
    EXPECT_EQ(window.behind(), 1u);
}

TEST(PerfWindow, ClearForgetsEverything)
{
    PerfWindow window;
    add_pulses(window, 10, 300 * MS);
    add_pulses(window, 1, PERF_HANG_US);

    window.clear();

    EXPECT_EQ(window.pulses(), 0u);
    EXPECT_EQ(window.slow(), 0u);
    EXPECT_EQ(window.hangs(), 0u);
    EXPECT_EQ(window.worst_us(), 0);
    EXPECT_EQ(window.percentile_99_us(), 0);
}
