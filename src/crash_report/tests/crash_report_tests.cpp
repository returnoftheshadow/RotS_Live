#include "rots/crash_report/crash_report.h"
#include "rots/crash_report/crash_watchdog.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using crash_report::CrashWatchdog;

namespace {

// Far longer than any countdown here.
constexpr std::chrono::seconds STUCK(60);
constexpr int CRASH_STATUS = 7;
// Contention test settings live at namespace scope because MSVC rejects implicit capture of local
// constexpr values inside a lambda without a default capture.
constexpr int LONG_THREAD_COUNT = 4;
constexpr int LONG_STEPS = 200;
constexpr std::chrono::milliseconds STEP_SIZE(250);
constexpr int WRONG_STATUS = CRASH_STATUS + 1;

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

TEST(CrashWatchdogDeathTest, SubIntervalCountdownEndsWithTheGivenStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(std::chrono::milliseconds(1), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, ZeroCountdownEndsWithTheGivenStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(std::chrono::milliseconds(0), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, NegativeCountdownEndsWithTheGivenStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(std::chrono::milliseconds(-500), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, TighteningWithZeroCountdownUsesTheNewStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            watchdog.start_countdown(STUCK, CRASH_STATUS + 1);
            watchdog.start_countdown(std::chrono::milliseconds(0), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, HugeCountdownClampsWithoutCancellingShorterCountdown)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            const std::chrono::milliseconds max_limit = std::chrono::milliseconds::max();
            watchdog.start_countdown(max_limit, CRASH_STATUS + 1);
            watchdog.start_countdown(std::chrono::milliseconds(0), CRASH_STATUS);
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}

TEST(CrashWatchdogDeathTest, ConcurrentLongCountdownDoesNotOverwriteShortStatus)
{
    EXPECT_EXIT(
        {
            CrashWatchdog watchdog;
            std::atomic<int> ready(0);
            std::atomic<bool> start_contention(false);
            std::vector<std::thread> long_threads;
            long_threads.reserve(LONG_THREAD_COUNT);

            for (int thread_index = 0; thread_index < LONG_THREAD_COUNT; ++thread_index) {
                long_threads.emplace_back([&watchdog, &ready, &start_contention]() -> void {
                    ready.fetch_add(1, std::memory_order_release);
                    while (!start_contention.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }

                    // Step downward while staying above the 0ms countdown so threads keep contending on CAS.
                    for (int step = 0; step < LONG_STEPS; ++step) {
                        const std::chrono::milliseconds long_limit = STUCK - STEP_SIZE * step;
                        watchdog.start_countdown(long_limit, WRONG_STATUS);
                    }
                });
            }

            while (ready.load(std::memory_order_acquire) < LONG_THREAD_COUNT) {
                std::this_thread::yield();
            }
            start_contention.store(true, std::memory_order_release);
            watchdog.start_countdown(std::chrono::milliseconds(0), CRASH_STATUS);

            for (std::thread& thread : long_threads) {
                thread.join();
            }
            std::this_thread::sleep_for(STUCK);
        },
        ::testing::ExitedWithCode(CRASH_STATUS), "");
}
