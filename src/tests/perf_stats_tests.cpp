#include "../perf_stats.h"

#include <cstdint>
#include <ctime>
#include <gtest/gtest.h>

namespace {
constexpr int64_t MS = 1000;

// A pulse of total_us with no steps and no processor time.
PulseSample pulse_of(int64_t total_us)
{
    PulseSample sample = {};
    sample.total_us = total_us;
    return sample;
}

// Adds count pulses of total_us each to window.
void add_pulses(PerfWindow& window, int count, int64_t total_us)
{
    for (int i = 0; i < count; ++i) {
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
    EXPECT_EQ(window.step_average_us(PerfStep::Autosave), 0);
    EXPECT_EQ(window.step_worst_us(PerfStep::Autosave), 0);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::Autosave));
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
    PerfWindow a;
    PerfWindow b;

    add_pulses(a, 100, 2700);
    add_pulses(a, 1, 200 * MS);
    add_pulses(b, 100, 3200);
    add_pulses(b, 1, 200 * MS);

    EXPECT_EQ(a.percentile_99_us(), 2800);
    EXPECT_EQ(b.percentile_99_us(), 3300);
}

TEST(PerfWindow, NinetyNinePercentIsInWholeMillisecondsFromTen)
{
    PerfWindow just_under;
    PerfWindow at_ten;
    PerfWindow at_limit;

    for (PerfWindow* window : { &just_under, &at_ten, &at_limit }) {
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
    const int autosave = static_cast<int>(PerfStep::Autosave);
    add_pulses(window, 99, 2 * MS);

    PulseSample sample = pulse_of(42 * MS);
    sample.step_us[autosave] = 40 * MS;
    sample.step_ran[autosave] = true;
    window.add(sample, 0);

    EXPECT_TRUE(window.step_ever_ran(PerfStep::Autosave));
    EXPECT_EQ(window.step_average_us(PerfStep::Autosave), 40 * MS);
    EXPECT_EQ(window.step_worst_us(PerfStep::Autosave), 40 * MS);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::Mobs));
}

TEST(PerfWindow, ASlowPulseIsLeftOutOfItsStepsAverageButNotItsWorst)
{
    PerfWindow window;
    const int zones = static_cast<int>(PerfStep::Zones);
    PulseSample sample = pulse_of(3 * MS);
    sample.step_us[zones] = 2 * MS;
    sample.step_ran[zones] = true;
    window.add(sample, 0);
    sample.total_us = PERF_SLOW_US;
    sample.step_us[zones] = 99 * MS;
    window.add(sample, 0);

    EXPECT_EQ(window.step_average_us(PerfStep::Zones), 2 * MS);
    EXPECT_EQ(window.step_runs(PerfStep::Zones), 1u);
    EXPECT_EQ(window.step_worst_us(PerfStep::Zones), 99 * MS);
}

TEST(PerfWindow, AStepSeenOnlyInSlowPulsesRanButHasNoAverage)
{
    PerfWindow window;
    const int zones = static_cast<int>(PerfStep::Zones);
    PulseSample sample = pulse_of(200 * MS);
    sample.step_us[zones] = 199 * MS;
    sample.step_ran[zones] = true;
    window.add(sample, 0);

    EXPECT_TRUE(window.step_ever_ran(PerfStep::Zones));
    EXPECT_EQ(window.step_average_us(PerfStep::Zones), 0);
    EXPECT_EQ(window.step_runs(PerfStep::Zones), 0u);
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
    EXPECT_EQ(window.step_average_us(PerfStep::Connections), 0);
}

TEST(PerfWindow, BadStepReturnsZero)
{
    PerfWindow window;
    add_pulses(window, 1, 5 * MS);

    for (const PerfStep bad_step : { PerfStep::Count, static_cast<PerfStep>(-1), static_cast<PerfStep>(9999) }) {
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
    hang.step_us[static_cast<int>(PerfStep::Mobs)] = 7190 * MS;
    hang.step_ran[static_cast<int>(PerfStep::Mobs)] = true;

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
    EXPECT_FALSE(window.step_ever_ran(PerfStep::Mobs));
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
