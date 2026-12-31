#include "rots/crash_report/crash_report.h"
#include "rots/crash_report/crash_watchdog.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

using crash_report::CrashWatchdog;

namespace {

// Far longer than any countdown here.
constexpr std::chrono::seconds STUCK(60);
constexpr int CRASH_STATUS = 7;

} // namespace

TEST(CrashReport, NamesTheSignalAndTheCalls)
{
    crash_report::prepare();
    testing::internal::CaptureStderr();
    crash_report::write(11);
    const std::string report = testing::internal::GetCapturedStderr();

    const std::string heading = "Error: signal 11:\n";
    EXPECT_EQ(report.compare(0, heading.size(), heading), 0) << report;
    EXPECT_NE(report.find("0x", heading.size()), std::string::npos) << "no call is named: " << report;
}

TEST(CrashWatchdogDeathTest, EndsAStuckProgramWithTheGivenStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(std::chrono::milliseconds(500), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, KeepsToTheSoonerOfTwoCountdowns)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(STUCK, CRASH_STATUS + 1);
            watchdog.start_countdown(std::chrono::milliseconds(500), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, ALaterCountdownDoesNotPutTheEndOff)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(std::chrono::milliseconds(500), CRASH_STATUS);
            watchdog.start_countdown(STUCK, CRASH_STATUS + 1);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, LeavesAProgramAloneWithoutACountdown)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            std::this_thread::sleep_for(std::chrono::seconds(1));
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}

TEST(CrashWatchdog, StopsAtOnceWhenDestroyed)
{
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    {
        CrashWatchdog watchdog;
        watchdog.start_countdown(STUCK, CRASH_STATUS);
    }
    EXPECT_LT(std::chrono::steady_clock::now() - started, STUCK);
}
