#include "rots/pulse_timing/log_limiter.h"
#include "rots/pulse_timing/perf_text.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <string_view>

using namespace rots::pulse_timing;

namespace {
constexpr std::int64_t MS = 1000;
constexpr std::int64_t SECOND = 1000000;
// The widest line a player's screen shows whole.
constexpr std::size_t SCREEN_COLUMNS = 78;

// Marks step as having run for step_us in sample.
void set_step(PulseSample& sample, PerfStep step, std::int64_t step_us)
{
    const std::size_t slot = static_cast<std::size_t>(step);
    sample.step_us[slot] = step_us;
    sample.step_ran[slot] = true;
}

// The spec's slow pulse: autosave 171 ms, mobs 6 ms, 182 ms in all with 31 ms of processor time.
PulseSample slow_autosave_pulse()
{
    PulseSample sample { };
    sample.total_us = 182 * MS;
    sample.cpu_us = 31 * MS;
    set_step(sample, PerfStep::MOBS, 6 * MS);
    set_step(sample, PerfStep::AUTOSAVE, 171 * MS);
    set_step(sample, PerfStep::COMBAT, 400);
    return sample;
}

// The network reading of the spec's slow network line.
PerfNetwork slow_network()
{
    PerfNetwork network = {};
    network.available = true;
    network.playing = 14;
    network.slowed = 9;
    network.typical_ms = 310;
    network.worst_ms = 900;
    network.usual_ms = 60;
    return network;
}

// Counts occurrences of wanted in text.
int count_of(std::string_view text, char wanted)
{
    int count = 0;
    for (const char letter : text) {
        if (letter == wanted) {
            ++count;
        }
    }

    return count;
}

// The local time 05:00 on 2026-12-19, so that the text shown is the same in every time zone.
time_t five_in_the_morning()
{
    std::tm parts = {};
    parts.tm_year = 2026 - 1900;
    parts.tm_mon = 11;
    parts.tm_mday = 19;
    parts.tm_hour = 5;
    parts.tm_isdst = -1;
    return std::mktime(&parts);
}

// Test fixture providing a shared output buffer and fixed local reference timestamp.
class PerfText : public testing::Test {
protected:
    // Where each test's text goes.
    char out[PERF_TEXT_SIZE] = "";
    // When the tests' pulses finish and their screens begin.
    const time_t FIVE_IN_THE_MORNING = five_in_the_morning();
};
} // namespace

TEST_F(PerfText, SlowLineNamesTheTwoSlowestSteps)
{
    EXPECT_TRUE(perf_slow_line(out, sizeof(out), slow_autosave_pulse(), nullptr, 14, 0));
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; 14 playing");
}

TEST_F(PerfText, SlowLineNamesTheCommandWhenCommandsWereSlowest)
{
    PulseSample sample { };
    sample.total_us = 152 * MS;
    sample.cpu_us = 150 * MS;
    set_step(sample, PerfStep::COMMANDS, 150 * MS);

    perf_slow_line(out, sizeof(out), sample, "who", 14, 0);
    EXPECT_STREQ(out, "PERF: slow pulse 152ms (cpu 150ms): commands 150ms (who); 14 playing");
}

TEST_F(PerfText, SlowLineWithoutACommandNameSaysWhatItCouldBe)
{
    PulseSample sample { };
    sample.total_us = 152 * MS;
    sample.cpu_us = 150 * MS;
    set_step(sample, PerfStep::COMMANDS, 150 * MS);

    perf_slow_line(out, sizeof(out), sample, nullptr, 14, 0);
    EXPECT_STREQ(out,
        "PERF: slow pulse 152ms (cpu 150ms): commands 150ms (shaping, text or menu); 14 playing");
}

TEST_F(PerfText, SlowLineLeavesOutTheCommandWhenAnotherStepWasSlower)
{
    PulseSample sample = slow_autosave_pulse();
    set_step(sample, PerfStep::COMMANDS, 8 * MS);

    perf_slow_line(out, sizeof(out), sample, "who", 14, 0);
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, commands 8ms; 14 playing");
}

TEST_F(PerfText, SlowLineSaysHowManyWereSkipped)
{
    perf_slow_line(out, sizeof(out), slow_autosave_pulse(), nullptr, 14, 4);
    EXPECT_STREQ(out,
        "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; 14 playing;"
        " 4 more slow pulses not logged");
}

TEST_F(PerfText, SlowLineWithoutProcessorTimeSaysUnknown)
{
    PulseSample sample = slow_autosave_pulse();
    sample.cpu_us = -1;

    perf_slow_line(out, sizeof(out), sample, nullptr, 14, 0);
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu unknown): autosave 171ms, mobs 6ms; 14 playing");
}

TEST_F(PerfText, NetworkLine)
{
    EXPECT_TRUE(perf_network_line(out, sizeof(out), slow_network()));
    EXPECT_STREQ(out, "PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms");
}

TEST_F(PerfText, ScreenMatchesTheSpec)
{
    PerfWindow window;
    PulseSample quiet { };
    quiet.total_us = 2 * MS;
    set_step(quiet, PerfStep::COMBAT, 1 * MS);
    set_step(quiet, PerfStep::MSDP, 999);
    set_step(quiet, PerfStep::INPUT, 1);
    for (int pulse_index = 0; pulse_index < 398; ++pulse_index) {
        window.add(quiet, FIVE_IN_THE_MORNING);
    }
    PulseSample slow { };
    slow.total_us = 182 * MS;
    set_step(slow, PerfStep::AUTOSAVE, 171 * MS);
    window.add(slow, FIVE_IN_THE_MORNING + 9 * 3600 + 20 * 60);
    PulseSample less_slow { };
    less_slow.total_us = 120 * MS;
    set_step(less_slow, PerfStep::AUTOSAVE, 109 * MS);
    window.add(less_slow, FIVE_IN_THE_MORNING + 10 * 3600);
    PerfNetwork network = {};
    network.available = true;
    network.playing = 14;
    network.typical_ms = 62;
    network.worst_ms = 240;

    EXPECT_TRUE(perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", window, 14,
        64 * 1024, network));
    EXPECT_STREQ(out,
        "Server performance since Sat Dec 19 05:00 (build Dec 12 21:40)\n\r"
        "\n\r"
        "Players       14 playing\n\r"
        "Memory        64 MB\n\r"
        "Network       62ms typical, 240ms worst\n\r"
        "\n\r"
        "Pulse time    2.7ms average, 2.1ms for 99% of pulses, 182ms worst\n\r"
        "Worst pulse   Dec 19 14:20\n\r"
        "Slow pulses   2 took 100ms or more, 0 took over 250ms\n\r"
        "Hangs         0\n\r"
        "\n\r"
        "Step         Average     Worst  What it does\n\r"
        "-----------------------------------------------------------------------------\n\r"
        "autosave       140ms     171ms  Saving every player\n\r"
        "combat         1.0ms     1.0ms  Fighting\n\r"
        "\n\r"
        "Under 1ms: msdp, input\n\r");
}

// The 99% and worst figures are limits, so the screen rounds them up, never down.
TEST_F(PerfText, ScreenRoundsTheNinetyNinePercentAndWorstUp)
{
    // Test case pairing a pulse duration with its expected rounded summary substring.
    struct RoundingCase {
        // Input pulse duration in microseconds.
        int64_t pulse_us;
        // Expected rounded summary fragment on the perf screen.
        const char* shown;
    };
    const RoundingCase cases[] = {
        { 26400, "27ms for 99% of pulses, 27ms worst" },
        { 2650, "2.7ms for 99% of pulses, 2.7ms worst" },
        { 9950, "10ms for 99% of pulses, 10ms worst" },
        { 182 * MS, "182ms for 99% of pulses, 182ms worst" },
    };
    for (const RoundingCase& test_case : cases) {
        PerfWindow window;
        PulseSample sample = {};
        sample.total_us = test_case.pulse_us;
        for (int pulse_index = 0; pulse_index < 100; ++pulse_index) {
            window.add(sample, FIVE_IN_THE_MORNING);
        }

        EXPECT_TRUE(perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "unknown", window, 0, 0,
            PerfNetwork {}));
        EXPECT_NE(std::string(out).find(test_case.shown), std::string::npos) << out;
    }
}

TEST_F(PerfText, ScreenOnAnEmptyWindow)
{
    EXPECT_TRUE(perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "unknown", PerfWindow(), 0, 0,
        PerfNetwork {}));

    const std::string screen = out;
    EXPECT_NE(screen.find("Pulse time    none timed yet\n\rHangs         0\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Memory        unknown"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Network       not available\n\r"), std::string::npos) << screen;
    EXPECT_EQ(screen.find("nan"), std::string::npos) << screen;
    EXPECT_EQ(screen.find("inf"), std::string::npos) << screen;
}

TEST_F(PerfText, ScreenWithEveryStepAndHugeNumbersFitsTheScreen)
{
    PerfWindow window;
    PulseSample sample = {};
    sample.total_us = 4999 * MS;
    for (std::size_t step_index = 0; step_index < static_cast<std::size_t>(PERF_STEP_COUNT); ++step_index) {
        sample.step_us[step_index] = 4999 * MS;
        sample.step_ran[step_index] = true;
    }
    window.add(sample, FIVE_IN_THE_MORNING);
    PerfNetwork network = slow_network();
    network.worst_ms = 999999;

    ASSERT_TRUE(perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", window, 255,
        4 * 1024 * 1024 - 1, network));

    const std::string screen = out;
    size_t start = 0;
    size_t end = screen.find("\n\r");
    while (end != std::string::npos) {
        EXPECT_LE(end - start, SCREEN_COLUMNS) << screen.substr(start, end - start);
        start = end + 2;
        end = screen.find("\n\r", start);
    }
    EXPECT_EQ(start, screen.size()) << "Expected the screen to end with a line break.";
}

// Every step quiet: no table, and the list of names wraps within the screen.
TEST_F(PerfText, ScreenOnlyNamesQuietSteps)
{
    PerfWindow window;
    PulseSample sample = {};
    sample.total_us = 1 * MS;
    for (std::size_t step_index = 0; step_index < static_cast<std::size_t>(PERF_STEP_COUNT); ++step_index) {
        sample.step_us[step_index] = 999 - static_cast<std::int64_t>(step_index);
        sample.step_ran[step_index] = true;
    }
    window.add(sample, FIVE_IN_THE_MORNING);

    ASSERT_TRUE(perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "unknown", window, 0, 0,
        PerfNetwork {}));

    const std::string screen = out;
    EXPECT_EQ(screen.find("What it does"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Hangs         0\n\r\n\r"
                          "Under 1ms: connections, input, delayed, commands, output, prompts, zones,\n\r"
                          "           mobs, combat, hourly, fast, msdp, autosave, other\n\r"),
        std::string::npos)
        << screen;
}

TEST_F(PerfText, ScreenShowsHangsApart)
{
    PerfWindow window;
    PulseSample hang = {};
    hang.total_us = 7200 * MS;
    window.add(hang, FIVE_IN_THE_MORNING + 3600);

    perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "unknown", window, 0, 0, PerfNetwork {});

    const std::string screen = out;
    EXPECT_NE(screen.find("Hangs         1 took 5 seconds or more, longest 7200ms at Dec 19 06:00\n\r"),
        std::string::npos)
        << screen;
    EXPECT_NE(screen.find("Pulse time    none timed yet"), std::string::npos) << screen;
}

TEST_F(PerfText, ScreenWithNobodyToReadSaysSo)
{
    PerfNetwork network = {};
    network.available = true;

    perf_screen(out, sizeof(out), FIVE_IN_THE_MORNING, "unknown", PerfWindow(), 0, 0, network);

    EXPECT_NE(std::string(out).find("Network       nobody to read\n\r"), std::string::npos) << out;
}

TEST_F(PerfText, HangLineSaysItCarriedOn)
{
    PulseSample sample { };
    sample.total_us = 7200 * MS;
    sample.cpu_us = 10 * MS;
    set_step(sample, PerfStep::MOBS, 7190 * MS);

    EXPECT_TRUE(perf_hang_line(out, sizeof(out), sample, nullptr, 14));
    EXPECT_STREQ(out,
        "PERF: game was stuck for 7200ms, then carried on (cpu 10ms): mobs 7190ms; 14 playing;"
        " left out of the averages");
}

TEST_F(PerfText, StuckLineNamesTheCommandAndTheScript)
{
    // 2026-12-19 00:00:00, already moved to local time, so no time zone changes it.
    constexpr std::int64_t MIDNIGHT_LOCAL = 1797638400;
    PerfPlace place { };
    place.step = static_cast<int>(PerfStep::DELAYED);
    place.command = "force";
    place.local_time = MIDNIGHT_LOCAL + 23 * 3600 + 4 * 60 + 7;
    place.script.kind = PerfScriptKind::SCRIPT;
    place.script.number = 2709;
    place.script.line = 12;

    const std::size_t length = perf_stuck_line(out, sizeof(out), place);

    EXPECT_STREQ(out,
        "2026-12-19 23:04:07 :: PERF: game is stuck, 5 seconds so far: command force, script #2709 line 12,"
        " in step: delayed\n");
    EXPECT_EQ(length, std::strlen(out));
}

TEST_F(PerfText, StuckLineNamesAMobProgram)
{
    PerfPlace place { };
    place.local_time = -1;
    place.step = static_cast<int>(PerfStep::ZONES);
    place.script.kind = PerfScriptKind::MOB_PROGRAM;
    place.script.number = 1540;
    place.script.line = 15;

    perf_stuck_line(out, sizeof(out), place);

    EXPECT_STREQ(out,
        "PERF: game is stuck, 5 seconds so far: mob 1540 program 15, in step: zones\n");
}

TEST_F(PerfText, StuckLineWithNothingKnown)
{
    PerfPlace place = {};
    place.local_time = INT64_MAX;
    place.step = -1;

    perf_stuck_line(out, sizeof(out), place);

    EXPECT_STREQ(out, "PERF: game is stuck, 5 seconds so far: in step: unknown\n");
}

TEST_F(PerfText, StuckLineDatesAgreeWithTheLibrary)
{
    PerfPlace place = {};
    // Every day until the 32-bit clock runs out, at its last second.
    for (int64_t when = 86399; when <= INT32_MAX; when += 86400) {
        const time_t library_time = static_cast<time_t>(when);
        const std::tm* const utc_parts = std::gmtime(&library_time);
        ASSERT_NE(utc_parts, nullptr);
        char expected[32];
        std::strftime(expected, sizeof(expected), "%Y-%m-%d %H:%M:%S :: ", utc_parts);
        place.local_time = when;
        perf_stuck_line(out, sizeof(out), place);
        const size_t expected_length = std::strlen(expected);
        ASSERT_EQ(std::string(out).compare(0, expected_length, expected), 0) << expected << out;
    }
}

TEST_F(PerfText, StuckLineIsSafeInAnyBufferAndWithAnyNumber)
{
    PerfPlace place { };
    place.step = 9999;
    place.command = "force";
    place.script.kind = PerfScriptKind::SCRIPT;
    place.script.number = INT32_MIN;
    place.script.line = INT32_MAX;
    EXPECT_GT(perf_stuck_line(out, sizeof(out), place), 0u);
    EXPECT_NE(std::string(out).find("script #-2147483648 line 2147483647"), std::string::npos) << out;

    for (size_t size = 0; size < 60; ++size) {
        char small[64];
        std::memset(small, '#', sizeof(small));
        const size_t length = perf_stuck_line(small, size, place);
        EXPECT_EQ(small[size], '#') << size;
        if (size == 0) {
            EXPECT_EQ(length, 0u) << size;
        } else {
            EXPECT_LT(length, size) << size;
        }
    }
    EXPECT_EQ(perf_stuck_line(nullptr, 100, place), 0u);
}

TEST_F(PerfText, HeaderAndRowHaveTheSameColumnCount)
{
    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_TRUE(perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", 60,
        PerfWindow(), PerfPlayers {}, 0, PerfNetwork {}));

    EXPECT_GT(count_of(header, '\t'), PERF_STEP_COUNT * 2);
    EXPECT_EQ(count_of(header, '\t'), count_of(out, '\t'));
    EXPECT_EQ(count_of(header, '\n'), 1);
    EXPECT_EQ(count_of(out, '\n'), 1);
}

TEST_F(PerfText, HistoryRowStartsWithTheHourAndItsTotals)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);
    PerfPlayers players = {};
    players.most = 19;
    players.average = 14.28;
    PerfNetwork network = slow_network();
    network.resent = 7;

    perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", 60, window, players,
        65536, network);

    const std::string expected = "2026-12-19 05:00\tDec 12 21:40\t60\t14.3\t19\t1\t182.000\t182.000\t182.000"
                                 "\t1\t0\t0\t0.000\t65536\t310\t900\t7\t";
    EXPECT_EQ(std::string(out).substr(0, expected.size()), expected);
}

TEST_F(PerfText, TinyBuffersAreSafe)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);
    const PerfNetwork network = slow_network();

    constexpr std::array<size_t, 3> TINY_SIZES = { 0, 1, 10 };
    for (const size_t size : TINY_SIZES) {
        for (int function = 0; function < 5; ++function) {
            char small[16];
            std::memset(small, '#', sizeof(small));
            bool whole = true;
            switch (function) {
            case 0:
                whole = perf_slow_line(small, size, slow_autosave_pulse(), "who", 14, 4);
                break;
            case 1:
                whole = perf_network_line(small, size, network);
                break;
            case 2:
                whole = perf_history_header(small, size);
                break;
            case 3:
                whole = perf_history_row(small, size, 0, "b", 1, window, PerfPlayers {}, 1, network);
                break;
            default:
                whole = perf_screen(small, size, 0, "b", window, 1, 1, network);
                break;
            }

            EXPECT_FALSE(whole) << "function " << function << " size " << size;
            EXPECT_EQ(small[size], '#') << "function " << function << " wrote past size " << size;
            if (size > 0) {
                const std::string written(small, size);
                EXPECT_NE(written.find('\0'), std::string::npos) << "function " << function;
            }
        }
    }
}

TEST_F(PerfText, MissingBuffersAndTextAreSafe)
{
    EXPECT_FALSE(perf_network_line(nullptr, 100, slow_network()));
    EXPECT_TRUE(perf_screen(out, sizeof(out), 0, nullptr, PerfWindow(), 0, 0, PerfNetwork {}));
    EXPECT_NE(std::string(out).find("(build unknown)"), std::string::npos) << out;
}

TEST_F(PerfText, BadStepNameIsAQuestionMark)
{
    EXPECT_STREQ(perf_step_name(PerfStep::AUTOSAVE), "autosave");
    EXPECT_STREQ(perf_step_name(PerfStep::COUNT), "?");
    EXPECT_STREQ(perf_step_name(static_cast<PerfStep>(-1)), "?");
}

TEST(LogLimiter, AllowsOneEveryGap)
{
    LogLimiter limiter(10 * SECOND);

    const std::optional<std::uint32_t> first = limiter.allow(0);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(*first, 0u);

    const std::optional<std::uint32_t> blocked_first = limiter.allow(9900 * MS);
    EXPECT_FALSE(blocked_first.has_value());

    const std::optional<std::uint32_t> second = limiter.allow(10 * SECOND);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, 1u);

    const std::optional<std::uint32_t> blocked_second = limiter.allow(11 * SECOND);
    EXPECT_FALSE(blocked_second.has_value());

    const std::optional<std::uint32_t> third = limiter.allow(20 * SECOND);
    ASSERT_TRUE(third.has_value());
    EXPECT_EQ(*third, 1u);
}

TEST(LogLimiter, TheFirstLineIsAllowedWheneverItComes)
{
    LogLimiter limiter(10 * SECOND);
    const std::optional<std::uint32_t> allowed = limiter.allow(3 * SECOND);
    ASSERT_TRUE(allowed.has_value());
    EXPECT_EQ(*allowed, 0u);
}
