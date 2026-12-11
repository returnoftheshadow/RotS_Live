// Each call site logs once per process, so these tests pass only on a test run's first pass: a
// repeated run (--gtest_repeat) finds their call sites already used.

#include "../log_once.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {

// How many times count_argument_evaluation has run.
int argument_evaluations = 0;

// Counts its own calls, so a test can see how often a log message's arguments are evaluated.
int count_argument_evaluation()
{
    ++argument_evaluations;
    return argument_evaluations;
}

// The number of times part appears in text.
std::size_t count_occurrences(std::string_view text, std::string_view part)
{
    std::size_t occurrences = 0;
    std::size_t position = text.find(part);
    while (position != std::string_view::npos) {
        ++occurrences;
        position = text.find(part, position + part.size());
    }
    return occurrences;
}

} // namespace

TEST(LogOnce, StdErrorLogsOnlyTheFirstCallAtACallSite)
{
    testing::internal::CaptureStderr();
    for (int attempt = 0; attempt < 3; ++attempt) {
        logStdErrorOnce("attempt %d failed", attempt);
    }
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(count_occurrences(output, "SYSERR: "), 1U) << output;
    EXPECT_NE(output.find("SYSERR: attempt 0 failed (log_once_tests.cpp:"), std::string::npos)
        << output;
    EXPECT_NE(output.find(", TestBody)\n"), std::string::npos) << output;
}

TEST(LogOnce, StdErrorLogsEachCallSiteOnce)
{
    testing::internal::CaptureStderr();
    for (int attempt = 0; attempt < 2; ++attempt) {
        logStdErrorOnce("first site");
        logStdErrorOnce("second site");
    }
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(count_occurrences(output, "first site"), 1U) << output;
    EXPECT_EQ(count_occurrences(output, "second site"), 1U) << output;
}

TEST(LogOnce, ArgumentsAreEvaluatedOnlyOnTheCallThatLogs)
{
    argument_evaluations = 0;

    testing::internal::CaptureStderr();
    for (int attempt = 0; attempt < 3; ++attempt) {
        logStdErrorOnce("evaluation %d", count_argument_evaluation());
    }
    testing::internal::GetCapturedStderr();

    EXPECT_EQ(argument_evaluations, 1);
}

TEST(LogOnce, MudErrorLogsOnlyTheFirstCallAtACallSite)
{
    testing::internal::CaptureStderr();
    for (int attempt = 0; attempt < 3; ++attempt) {
        logMudErrorOnce("mud attempt %d failed", attempt);
    }
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(count_occurrences(output, "SYSERR: "), 1U) << output;
    EXPECT_NE(output.find("SYSERR: mud attempt 0 failed (log_once_tests.cpp:"), std::string::npos)
        << output;
}

TEST(LogOnce, KeepsTheLocationAfterAMessageTooLongForTheLine)
{
    const std::string long_message(log_once_detail::LINE_SIZE, 'x');

    testing::internal::CaptureStderr();
    logStdErrorOnce("%s", long_message.c_str());
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_LT(output.size(), log_once_detail::LINE_SIZE) << output.size();
    EXPECT_NE(output.find("x (log_once_tests.cpp:"), std::string::npos);
    EXPECT_NE(output.find(", TestBody)\n"), std::string::npos);
}
