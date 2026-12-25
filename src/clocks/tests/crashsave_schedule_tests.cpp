#include "rots/clocks/crashsave_schedule.h"
#include <gtest/gtest.h>

TEST(CrashsaveSchedule, IntervalPulsesBasic)
{
    EXPECT_EQ(autosave_interval_pulses(240, 4), 960);
    EXPECT_EQ(autosave_interval_pulses(30, 4), 120);
    EXPECT_EQ(autosave_interval_pulses(15, 4), 60); // Exactly the 15-second floor.
    EXPECT_EQ(autosave_interval_pulses(60, 4), 240);
}

TEST(CrashsaveSchedule, IntervalPulsesClampsBelowMinimum)
{
    EXPECT_EQ(autosave_interval_pulses(14, 4), 60);
    EXPECT_EQ(autosave_interval_pulses(1, 4), 60);
    EXPECT_EQ(autosave_interval_pulses(0, 4), 60);
    EXPECT_EQ(autosave_interval_pulses(-5, 4), 60);
    EXPECT_EQ(autosave_interval_pulses(30, 0), 30); // Clamps tics_per_second to at least 1.
    EXPECT_EQ(autosave_interval_pulses(0, 0), 15);
}

TEST(CrashsaveSchedule, TimerFiresOnIntervalAndResets)
{
    AutosaveTimer timer;
    for (int pulse = 0; pulse < 119; ++pulse) {
        EXPECT_FALSE(timer.tick(120)) << "unexpected fire at pulse " << pulse;
    }
    EXPECT_TRUE(timer.tick(120));

    for (int pulse = 0; pulse < 119; ++pulse) {
        EXPECT_FALSE(timer.tick(120)) << "unexpected fire after reset at pulse " << pulse;
    }
    EXPECT_TRUE(timer.tick(120));
}

TEST(CrashsaveSchedule, TimerIntervalOfOneFiresEveryPulse)
{
    AutosaveTimer timer;
    EXPECT_TRUE(timer.tick(1));
    EXPECT_TRUE(timer.tick(1));
}

TEST(CrashsaveSchedule, TimerClampsNonPositiveInterval)
{
    AutosaveTimer timer;
    EXPECT_TRUE(timer.tick(0));
    EXPECT_TRUE(timer.tick(0));
}

TEST(CrashsaveSchedule, RetainsAccumulatedPulsesWhenTheIntervalChanges)
{
    AutosaveTimer timer;
    EXPECT_FALSE(timer.tick(3));
    EXPECT_FALSE(timer.tick(5));
    EXPECT_TRUE(timer.tick(2));
    EXPECT_EQ(0, timer.pulses_since_fire);
    EXPECT_TRUE(timer.tick(0));
}
