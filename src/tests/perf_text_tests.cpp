#include "../perf_text.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <gtest/gtest.h>
#include <sstream>
#include <string>

namespace {
constexpr int64_t MS = 1000;
constexpr int64_t SECOND = 1000000;
// 2026-12-19 05:00:00 UTC.
constexpr time_t FIVE_IN_THE_MORNING = 1797656400;
// The widest line a player's screen shows whole.
constexpr size_t SCREEN_COLUMNS = 78;

// Marks step as having run for step_us in sample.
void set_step(PulseSample& sample, PerfStep step, int64_t step_us)
{
    sample.step_us[static_cast<int>(step)] = step_us;
    sample.step_ran[static_cast<int>(step)] = true;
}

// The spec's slow pulse: autosave 171 ms, mobs 6 ms, 182 ms in all with 31 ms of processor time.
PulseSample slow_autosave_pulse()
{
    PulseSample sample = {};
    sample.total_us = 182 * MS;
    sample.cpu_us = 31 * MS;
    set_step(sample, PerfStep::Mobs, 6 * MS);
    set_step(sample, PerfStep::Autosave, 171 * MS);
    set_step(sample, PerfStep::Combat, 400);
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

int count_of(const std::string& text, char wanted)
{
    int count = 0;
    for (const char letter : text) {
        if (letter == wanted) {
            ++count;
        }
    }
    return count;
}

// The field of row under name in header; "missing" without one.
std::string column_of(const std::string& header, const std::string& row, const std::string& name)
{
    std::istringstream names(header.substr(0, header.find('\n')));
    std::istringstream values(row.substr(0, row.find('\n')));
    std::string column_name;
    std::string value;
    while (std::getline(names, column_name, '\t') && std::getline(values, value, '\t')) {
        if (column_name == name) {
            return value;
        }
    }
    return "missing";
}

// A report of sample with nothing else known.
PerfPulseReport report_of(const PulseSample& sample, const char* command = nullptr, uint32_t skipped = 0)
{
    PerfPulseReport report;
    report.sample = sample;
    report.command = command;
    report.playing = 14;
    report.skipped = skipped;
    return report;
}

// A script that ran for took_us.
PerfScriptRun script_run(int number, int64_t took_us)
{
    PerfScriptRun run;
    run.kind = PerfScriptKind::Script;
    run.number = number;
    run.took_us = took_us;
    return run;
}

// Runs each test with times shown in UTC, whatever the machine's own zone.
class PerfText : public testing::Test {
protected:
    void SetUp() override
    {
        const char* zone = getenv("TZ");
        had_zone = zone != nullptr;
        if (had_zone) {
            previous_zone = zone;
        }
        setenv("TZ", "UTC", 1);
        tzset();
    }

    void TearDown() override
    {
        if (had_zone) {
            setenv("TZ", previous_zone.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

    char out[PERF_TEXT_SIZE] = "";

    // Writes the screen for these numbers, with the same pulses for the last minute as since boot.
    bool show(time_t since, const char* build, const PerfWindow& window, int playing, long memory_kb,
        const PerfNetwork& network)
    {
        PerfScreen screen;
        screen.since = since;
        screen.build = build;
        screen.playing = playing;
        screen.network = network;
        screen.boot = &window;
        screen.minute = &window;
        screen.game_memory_kb = memory_kb;
        return perf_screen(out, sizeof(out), screen);
    }

private:
    bool had_zone = false;
    std::string previous_zone;
};
} // namespace

TEST_F(PerfText, SlowLineNamesTheTwoSlowestSteps)
{
    EXPECT_TRUE(perf_slow_line(out, sizeof(out), report_of(slow_autosave_pulse())));
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; log writes 0ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineNamesTheCommandWhenCommandsWereSlowest)
{
    PulseSample sample = {};
    sample.total_us = 152 * MS;
    sample.cpu_us = 150 * MS;
    set_step(sample, PerfStep::Commands, 150 * MS);

    perf_slow_line(out, sizeof(out), report_of(sample, "who"));
    EXPECT_STREQ(out, "PERF: slow pulse 152ms (cpu 150ms): commands 150ms (who); log writes 0ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineWithoutACommandNameSaysWhatItCouldBe)
{
    PulseSample sample = {};
    sample.total_us = 152 * MS;
    sample.cpu_us = 150 * MS;
    set_step(sample, PerfStep::Commands, 150 * MS);

    perf_slow_line(out, sizeof(out), report_of(sample));
    EXPECT_STREQ(out,
        "PERF: slow pulse 152ms (cpu 150ms): commands 150ms (shaping, text or menu); log writes 0ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineLeavesOutTheCommandWhenAnotherStepWasSlower)
{
    PulseSample sample = slow_autosave_pulse();
    set_step(sample, PerfStep::Commands, 8 * MS);

    perf_slow_line(out, sizeof(out), report_of(sample, "who"));
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, commands 8ms; log writes 0ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineSaysHowManyWereSkipped)
{
    perf_slow_line(out, sizeof(out), report_of(slow_autosave_pulse(), nullptr, 4));
    EXPECT_STREQ(out,
        "PERF: slow pulse 182ms (cpu 31ms): autosave 171ms, mobs 6ms; log writes 0ms; server unknown; 14 playing;"
        " 4 more slow pulses not logged");
}

TEST_F(PerfText, SlowLineWithoutProcessorTimeSaysUnknown)
{
    PulseSample sample = slow_autosave_pulse();
    sample.cpu_us = -1;

    perf_slow_line(out, sizeof(out), report_of(sample));
    EXPECT_STREQ(out, "PERF: slow pulse 182ms (cpu unknown): autosave 171ms, mobs 6ms; log writes 0ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineNamesWhatRanBesideItsStep)
{
    PulseSample sample = {};
    sample.total_us = 2595 * MS;
    sample.log_us = 2590 * MS;
    set_step(sample, PerfStep::Zones, 2594 * MS);
    PerfPulseReport report = report_of(sample);
    report.actions[static_cast<int>(PerfStep::Zones)].step = PerfStep::Zones;
    report.actions[static_cast<int>(PerfStep::Zones)].took_us = 2594 * MS;
    report.actions[static_cast<int>(PerfStep::Zones)].zone = 132;
    report.server.elapsed_us = 41 * 1000 * MS;
    report.server.cpu_known = true;
    report.server.disk_known = true;
    report.server.disk_wait_ms = 2600;

    EXPECT_TRUE(perf_slow_line(out, sizeof(out), report));
    EXPECT_STREQ(out,
        "PERF: slow pulse 2595ms (cpu 0ms): zones 2594ms (zone #132 took 2594ms); log writes 2590ms;"
        " server: host took 0ms, disk wait 2600ms or more in 41s; 14 playing");
}

TEST_F(PerfText, SlowLineNamesAMobWithItsScriptProgramAndCommand)
{
    PulseSample sample = {};
    sample.total_us = 310 * MS;
    set_step(sample, PerfStep::Mobs, 306 * MS);
    PerfPulseReport report = report_of(sample);
    report.actions[static_cast<int>(PerfStep::Mobs)].step = PerfStep::Mobs;
    report.actions[static_cast<int>(PerfStep::Mobs)].took_us = 300 * MS;
    report.actions[static_cast<int>(PerfStep::Mobs)].mob = 1234;
    report.actions[static_cast<int>(PerfStep::Mobs)].program = 31;
    report.actions[static_cast<int>(PerfStep::Mobs)].script = script_run(567, 250 * MS);
    report.actions[static_cast<int>(PerfStep::Mobs)].command = "say";
    report.actions[static_cast<int>(PerfStep::Mobs)].command_us = 20 * MS;

    perf_slow_line(out, sizeof(out), report);
    EXPECT_NE(std::string(out).find(
                  "mobs 306ms (mob #1234, program #31 took 300ms, script #567 took 250ms, command say took 20ms);"),
        std::string::npos)
        << out;
}

TEST_F(PerfText, SlowLineNamesNothingForAnActionThatIsQuickNamelessOrInAStepNotShown)
{
    PulseSample sample = {};
    sample.total_us = 310 * MS;
    set_step(sample, PerfStep::Mobs, 306 * MS);
    PerfAction quick;
    quick.step = PerfStep::Mobs;
    quick.took_us = 999;
    quick.mob = 1;
    PerfAction nameless;
    nameless.step = PerfStep::Mobs;
    nameless.took_us = 200 * MS;
    PerfAction elsewhere;
    elsewhere.step = PerfStep::Combat;
    elsewhere.took_us = 200 * MS;
    elsewhere.script = script_run(1, 200 * MS);

    for (const PerfAction& action : { quick, nameless, elsewhere }) {
        PerfPulseReport report = report_of(sample);
        report.actions[static_cast<int>(action.step)] = action;
        perf_slow_line(out, sizeof(out), report);
        EXPECT_NE(std::string(out).find("mobs 306ms; log writes"), std::string::npos) << out;
    }
}

TEST_F(PerfText, SlowLineAddsTheScriptATypedCommandSetOff)
{
    PulseSample sample = {};
    sample.total_us = 152 * MS;
    set_step(sample, PerfStep::Commands, 150 * MS);
    PerfPulseReport report = report_of(sample, "open");
    report.command_us = 149 * MS;
    report.command_script = script_run(567, 140 * MS);
    // Another player's, which the line must not mix in.
    report.actions[static_cast<int>(PerfStep::Commands)].step = PerfStep::Commands;
    report.actions[static_cast<int>(PerfStep::Commands)].took_us = 40 * MS;
    report.actions[static_cast<int>(PerfStep::Commands)].script = script_run(999, 40 * MS);

    perf_slow_line(out, sizeof(out), report);
    EXPECT_NE(std::string(out).find("commands 150ms (open took 149ms, script #567 took 140ms);"), std::string::npos) << out;
}

TEST_F(PerfText, SlowLineLeavesOutAScriptAndCommandThatWereQuick)
{
    PulseSample sample = {};
    sample.total_us = 310 * MS;
    set_step(sample, PerfStep::Mobs, 306 * MS);
    PerfPulseReport report = report_of(sample);
    report.actions[static_cast<int>(PerfStep::Mobs)].step = PerfStep::Mobs;
    report.actions[static_cast<int>(PerfStep::Mobs)].took_us = 300 * MS;
    report.actions[static_cast<int>(PerfStep::Mobs)].mob = 1234;
    report.actions[static_cast<int>(PerfStep::Mobs)].script = script_run(567, 999);
    report.actions[static_cast<int>(PerfStep::Mobs)].command = "say";
    report.actions[static_cast<int>(PerfStep::Mobs)].command_us = 10;

    perf_slow_line(out, sizeof(out), report);
    EXPECT_NE(std::string(out).find("mobs 306ms (mob #1234 took 300ms);"), std::string::npos) << out;
}

TEST_F(PerfText, OwnLine)
{
    EXPECT_TRUE(perf_own_line(out, sizeof(out), 2000 * MS, PerfServerUse(), 14));
    EXPECT_STREQ(out, "PERF: writing the timer's own line took 2000ms; server unknown; 14 playing");
}

TEST_F(PerfText, SlowLineSaysWhichServerReadingIsMissing)
{
    PerfPulseReport report = report_of(slow_autosave_pulse());
    report.server.disk_known = true;
    perf_slow_line(out, sizeof(out), report);
    EXPECT_NE(std::string(out).find("server: host unknown, disk wait 0ms or more in 0s;"), std::string::npos) << out;

    report.server.disk_known = false;
    report.server.cpu_known = true;
    perf_slow_line(out, sizeof(out), report);
    EXPECT_NE(std::string(out).find("server: host took 0ms, disk unknown in 0s;"), std::string::npos) << out;
}

TEST_F(PerfText, LateLine)
{
    PerfServerUse server;
    server.elapsed_us = 20 * 1000 * MS;
    server.cpu_known = true;
    server.host_took_ms = 840;
    server.disk_known = true;

    EXPECT_TRUE(perf_late_line(out, sizeof(out), 850 * MS, server, 14, 0));
    EXPECT_STREQ(out, "PERF: woke 850ms late; server: host took 840ms, disk wait 0ms or more in 20s; 14 playing");
    perf_late_line(out, sizeof(out), 850 * MS, PerfServerUse(), 14, 2);
    EXPECT_STREQ(out, "PERF: woke 850ms late; server unknown; 14 playing; 2 more late wake-ups not logged");
}

TEST_F(PerfText, NetworkLine)
{
    EXPECT_TRUE(perf_network_line(out, sizeof(out), slow_network()));
    EXPECT_STREQ(out, "PERF: network slow for 9 of 14 playing: typical 310ms, usually 60ms");
}

TEST_F(PerfText, ScreenMatchesTheSpec)
{
    PerfWindow window;
    PulseSample quiet = {};
    quiet.total_us = 2 * MS;
    set_step(quiet, PerfStep::Combat, 1 * MS);
    set_step(quiet, PerfStep::Msdp, 999);
    set_step(quiet, PerfStep::Input, 1);
    for (int i = 0; i < 398; ++i) {
        window.add(quiet, FIVE_IN_THE_MORNING);
    }
    PulseSample slow = {};
    slow.total_us = 182 * MS;
    set_step(slow, PerfStep::Autosave, 171 * MS);
    window.add(slow, FIVE_IN_THE_MORNING + 9 * 3600 + 20 * 60);
    PulseSample less_slow = {};
    less_slow.total_us = 120 * MS;
    set_step(less_slow, PerfStep::Autosave, 109 * MS);
    window.add(less_slow, FIVE_IN_THE_MORNING + 10 * 3600);
    PerfNetwork network = {};
    network.available = true;
    network.playing = 14;
    network.typical_ms = 62;
    network.worst_ms = 240;

    window.add_late(850 * MS);
    PerfScreen screen;
    screen.since = FIVE_IN_THE_MORNING;
    screen.build = "Dec 12 21:40";
    screen.commit = "2cf0695d";
    screen.playing = 14;
    screen.network = network;
    screen.boot = &window;
    screen.minute = &window;
    screen.log_us = 400;
    screen.log_worst_us = 100;
    PulseSample worst = {};
    set_step(worst, PerfStep::Commands, 171 * MS);
    set_step(worst, PerfStep::Mobs, 9 * MS);
    PerfPulseReport report = report_of(worst, "zreset");
    report.command_us = 170 * MS;
    screen.worst = &report;
    screen.server.cpu_known = true;
    screen.server.cpu_percent = 12.2;
    screen.server.disk_known = true;
    screen.server.disk_wait_ms = 40;
    screen.game_cpu_percent = 0.4;
    screen.game_memory_kb = 64 * 1024;
    screen.server_memory_used_kb = 1887437;
    screen.server_memory_total_kb = 3984589;
    screen.server_load = 0.19;

    EXPECT_TRUE(perf_screen(out, sizeof(out), screen));
    EXPECT_STREQ(out,
        "SERVER PERFORMANCE\n\r"
        "\n\r"
        "Right now\n\r"
        "  Players       14 playing\n\r"
        "  Network       62ms typical, 240ms worst\n\r"
        "\n\r"
        "Last minute\n\r"
        "  Whole server  CPU 12%, memory 1.8 of 3.8 GB, load 0.19\n\r"
        "  Game          CPU 0.4%, memory 64 MB\n\r"
        "  Pulses        2.0ms average, 182ms worst\n\r"
        "  Freezes       1 late wake-up, worst 850ms\n\r"
        "  Log writes    0.4ms in all, longest 0.1ms\n\r"
        "  Stalls        host took 0ms, disk wait 40ms or more\n\r"
        "\n\r"
        "This boot: since Sat Dec 19 05:00\n\r"
        "  Build         Dec 12 21:40 (2cf0695d)\n\r"
        "  Pulses        2.0ms average, 2.1ms for 99% of pulses, 182ms worst\n\r"
        "  Worst pulse   Dec 19 14:20, commands 171ms (zreset took 170ms)\n\r"
        "  Slow pulses   2 took 100ms or more, 0 took over 250ms\n\r"
        "  Late wake-ups 1, worst 850ms\n\r"
        "  Hangs         0\n\r"
        "\n\r"
        "  Step         Average     Worst  What it does\n\r"
        "  ---------------------------------------------------------------------------\n\r"
        "  autosave           -     171ms  Saving every player\n\r"
        "  combat         1.0ms     1.0ms  Fighting\n\r"
        "\n\r"
        "  Under 1ms: msdp, input\n\r");
}

// The 99% and worst figures are limits, so the screen rounds them up, never down.
TEST_F(PerfText, ScreenRoundsTheNinetyNinePercentAndWorstUp)
{
    const struct {
        int64_t pulse_us;
        const char* shown;
    } cases[] = {
        { 26400, "27ms for 99% of pulses, 27ms worst" },
        { 2650, "2.7ms for 99% of pulses, 2.7ms worst" },
        { 9950, "10ms for 99% of pulses, 10ms worst" },
        { 182 * MS, "182ms for 99% of pulses, 182ms worst" },
    };
    for (const auto& one : cases) {
        PerfWindow window;
        PulseSample sample = {};
        sample.total_us = one.pulse_us;
        for (int i = 0; i < 100; ++i) {
            window.add(sample, FIVE_IN_THE_MORNING);
        }

        EXPECT_TRUE(show(FIVE_IN_THE_MORNING, "unknown", window, 0, 0, PerfNetwork {}));
        EXPECT_NE(std::string(out).find(one.shown), std::string::npos) << out;
    }
}

TEST_F(PerfText, ScreenOnAnEmptyWindow)
{
    EXPECT_TRUE(show(FIVE_IN_THE_MORNING, "unknown", PerfWindow(), 0, 0, PerfNetwork {}));

    const std::string screen = out;
    EXPECT_NE(screen.find("  Pulses        none timed yet\n\r  Late wake-ups 0\n\r  Hangs         0\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Game          CPU unknown\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("  Network       not available\n\r"), std::string::npos) << screen;
    EXPECT_EQ(screen.find("nan"), std::string::npos) << screen;
    EXPECT_EQ(screen.find("inf"), std::string::npos) << screen;
}

TEST_F(PerfText, ScreenWithEveryStepAndHugeNumbersFitsTheScreen)
{
    PerfWindow window;
    PulseSample sample = {};
    sample.total_us = 4999 * MS;
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        sample.step_us[i] = 4999 * MS;
        sample.step_ran[i] = true;
    }
    window.add(sample, FIVE_IN_THE_MORNING);
    PerfNetwork network = slow_network();
    network.worst_ms = 999999;

    ASSERT_TRUE(show(FIVE_IN_THE_MORNING, "Dec 12 21:40", window, 255, 4 * 1024 * 1024 - 1, network));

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
    for (int i = 0; i < PERF_STEP_COUNT; ++i) {
        sample.step_us[i] = 999 - i;
        sample.step_ran[i] = true;
    }
    window.add(sample, FIVE_IN_THE_MORNING);

    ASSERT_TRUE(show(FIVE_IN_THE_MORNING, "unknown", window, 0, 0, PerfNetwork {}));

    const std::string screen = out;
    EXPECT_EQ(screen.find("What it does"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Hangs         0\n\r\n\r"
                          "  Under 1ms: connections, input, delayed, commands, output, prompts, zones,\n\r"
                          "             mobs, combat, hourly, fast, msdp, autosave, other\n\r"),
        std::string::npos)
        << screen;
}

TEST_F(PerfText, ScreenShowsHangsApart)
{
    PerfWindow window;
    PulseSample hang = {};
    hang.total_us = 7200 * MS;
    window.add(hang, FIVE_IN_THE_MORNING + 3600);

    show(FIVE_IN_THE_MORNING, "unknown", window, 0, 0, PerfNetwork {});

    const std::string screen = out;
    EXPECT_NE(screen.find("Hangs         1 took 5 seconds or more, longest 7200ms at Dec 19 06:00\n\r"),
        std::string::npos)
        << screen;
    EXPECT_NE(screen.find("Pulses        none timed yet"), std::string::npos) << screen;
}

TEST_F(PerfText, ScreenShowsNoAverageWhenEveryPulseWasSlow)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);

    show(FIVE_IN_THE_MORNING, "unknown", window, 0, 0, PerfNetwork {});

    EXPECT_NE(std::string(out).find("Pulses        - average, 182ms for 99% of pulses, 182ms worst\n\r"),
        std::string::npos)
        << out;
}

TEST_F(PerfText, ScreenWithNobodyToReadSaysSo)
{
    PerfNetwork network = {};
    network.available = true;

    show(FIVE_IN_THE_MORNING, "unknown", PerfWindow(), 0, 0, network);

    EXPECT_NE(std::string(out).find("Network       nobody to read\n\r"), std::string::npos) << out;
}

TEST_F(PerfText, HangLineSaysItCarriedOn)
{
    PulseSample sample = {};
    sample.total_us = 7200 * MS;
    sample.cpu_us = 10 * MS;
    set_step(sample, PerfStep::Mobs, 7190 * MS);

    EXPECT_TRUE(perf_hang_line(out, sizeof(out), report_of(sample)));
    EXPECT_STREQ(out,
        "PERF: game was stuck for 7200ms, then carried on (cpu 10ms): mobs 7190ms; log writes 0ms; server unknown; 14 playing;"
        " left out of the averages");
}

TEST_F(PerfText, StuckLineNamesTheCommandAndTheScript)
{
    PerfPlace place = {};
    place.step = static_cast<int>(PerfStep::Delayed);
    place.command = "force";
    place.local_time = FIVE_IN_THE_MORNING + 18 * 3600 + 4 * 60 + 7;
    place.kind = PerfScriptKind::Script;
    place.number = 2709;
    place.line = 12;

    const size_t length = perf_stuck_line(out, sizeof(out), place);

    EXPECT_STREQ(out,
        "2026-12-19 23:04:07 :: PERF: game is stuck, 5 seconds so far: command force, script #2709 line 12,"
        " in step: delayed\n");
    EXPECT_EQ(length, strlen(out));
}

TEST_F(PerfText, StuckLineNamesAMobProgram)
{
    PerfPlace place = {};
    place.local_time = -1;
    place.step = static_cast<int>(PerfStep::Zones);
    place.kind = PerfScriptKind::MobProgram;
    place.number = 1540;
    place.line = 15;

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
        char expected[32];
        strftime(expected, sizeof(expected), "%Y-%m-%d %H:%M:%S :: ", gmtime(&library_time));
        place.local_time = when;
        perf_stuck_line(out, sizeof(out), place);
        ASSERT_EQ(std::string(out).compare(0, strlen(expected), expected), 0) << expected << out;
    }
}

TEST_F(PerfText, StuckLineIsSafeInAnyBufferAndWithAnyNumber)
{
    PerfPlace place = {};
    place.step = 9999;
    place.command = "force";
    place.kind = PerfScriptKind::Script;
    place.number = INT32_MIN;
    place.line = INT32_MAX;
    EXPECT_GT(perf_stuck_line(out, sizeof(out), place), 0u);
    EXPECT_NE(std::string(out).find("script #-2147483648 line 2147483647"), std::string::npos) << out;

    for (size_t size = 0; size < 60; ++size) {
        char small[64];
        memset(small, '#', sizeof(small));
        const size_t length = perf_stuck_line(small, size, place);
        EXPECT_EQ(small[size], '#') << size;
        EXPECT_TRUE(size == 0 ? length == 0 : length < size) << size;
    }
    EXPECT_EQ(perf_stuck_line(nullptr, 100, place), 0u);
}

TEST_F(PerfText, HeaderAndRowHaveTheSameColumnCount)
{
    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_TRUE(perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", "abc123",
        PerfWindow(), PerfHour()));

    EXPECT_GT(count_of(header, '\t'), PERF_STEP_COUNT * 2);
    EXPECT_EQ(count_of(header, '\t'), count_of(out, '\t'));
    EXPECT_EQ(count_of(header, '\n'), 1);
    EXPECT_EQ(count_of(out, '\n'), 1);
}

TEST_F(PerfText, HistoryRowStartsWithTheHourAndItsTotals)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);
    PerfHour hour;
    hour.minutes = 60;
    hour.players.most = 19;
    hour.players.average = 14.25;
    hour.memory_kb = 65536;
    hour.network = slow_network();
    hour.network.resent = 7;

    perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "Dec 12 21:40", "abc123", window, hour);

    const std::string expected = "2026-12-19 05:00\tDec 12 21:40\t60\t14.2\t19\t1\t-\t182.000\t182.000"
                                 "\t1\t0\t0\t0.000\t65536\t310\t900\t7\t";
    EXPECT_EQ(std::string(out).substr(0, expected.size()), expected);
}

// A 0 here would make an hour with nothing but slow pulses the best one in the file.
TEST_F(PerfText, AnHourWithOnlySlowPulsesHasNoAverages)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);
    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_TRUE(perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "b", "abc123", window, PerfHour()));

    EXPECT_EQ(column_of(header, out, "avg_ms"), "-");
    EXPECT_EQ(column_of(header, out, "worst_ms"), "182.000");
    EXPECT_EQ(column_of(header, out, "autosave_avg_ms"), "-");
    EXPECT_EQ(column_of(header, out, "autosave_worst_ms"), "171.000");
}

TEST_F(PerfText, AnHourWithOnlyAHangHasNoPulseFigures)
{
    PerfWindow window;
    PulseSample hang = {};
    hang.total_us = 7200 * MS;
    window.add(hang, FIVE_IN_THE_MORNING);
    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_TRUE(perf_history_row(out, sizeof(out), FIVE_IN_THE_MORNING, "b", "abc123", window, PerfHour()));

    EXPECT_EQ(column_of(header, out, "pulses"), "0");
    EXPECT_EQ(column_of(header, out, "avg_ms"), "-");
    EXPECT_EQ(column_of(header, out, "p99_ms"), "-");
    EXPECT_EQ(column_of(header, out, "worst_ms"), "-");
    EXPECT_EQ(column_of(header, out, "longest_hang_ms"), "7200.000");
}

TEST_F(PerfText, HistoryRowEndsWithTheServerTheStepRunsAndTheCommit)
{
    PerfWindow window;
    PulseSample quick = {};
    quick.total_us = 2 * MS;
    set_step(quick, PerfStep::Input, 1 * MS);
    window.add(quick, 0);
    window.add(slow_autosave_pulse(), 0);
    window.add_late(850 * MS);
    PerfHour hour;
    hour.server_cpu.count = 2;
    hour.server_cpu.sum = 30;
    hour.server_cpu.worst = 20;
    hour.disk_known = true;
    hour.disk_wait_ms = 77;
    hour.log_us = 3 * MS;
    hour.log_worst_us = 2 * MS;

    ASSERT_TRUE(perf_history_row(out, sizeof(out), 0, "b", "abc123", window, hour));
    const std::string expected = "\t15.0\t20.0\t-\t-\t-\t77\t3.000\t2.000\t1\t850.000\t182.000"
                                 "\t0\t1\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\t0\tabc123\n";
    const std::string row = out;
    ASSERT_GT(row.size(), expected.size());
    EXPECT_EQ(row.substr(row.size() - expected.size()), expected);
}

TEST_F(PerfText, TinyBuffersAreSafe)
{
    PerfWindow window;
    window.add(slow_autosave_pulse(), FIVE_IN_THE_MORNING);
    const PerfNetwork network = slow_network();
    PerfScreen screen;
    screen.boot = &window;

    for (const size_t size : { size_t(0), size_t(1), size_t(10) }) {
        for (int function = 0; function < 5; ++function) {
            char small[16];
            memset(small, '#', sizeof(small));
            bool whole = true;
            switch (function) {
            case 0:
                whole = perf_slow_line(small, size, report_of(slow_autosave_pulse(), "who", 4));
                break;
            case 1:
                whole = perf_network_line(small, size, network);
                break;
            case 2:
                whole = perf_history_header(small, size);
                break;
            case 3:
                whole = perf_history_row(small, size, 0, "b", "c", window, PerfHour());
                break;
            default:
                whole = perf_screen(small, size, screen);
                break;
            }

            EXPECT_FALSE(whole) << "function " << function << " size " << size;
            EXPECT_EQ(small[size], '#') << "function " << function << " wrote past size " << size;
            if (size > 0) {
                EXPECT_LT(strnlen(small, sizeof(small)), size);
            }
        }
    }
}

TEST_F(PerfText, MissingBuffersAndTextAreSafe)
{
    EXPECT_FALSE(perf_network_line(nullptr, 100, slow_network()));
    EXPECT_TRUE(show(0, nullptr, PerfWindow(), 0, 0, PerfNetwork {}));
    EXPECT_NE(std::string(out).find("Build         unknown\n\r"), std::string::npos) << out;
}

TEST_F(PerfText, BadStepNameIsAQuestionMark)
{
    EXPECT_STREQ(perf_step_name(PerfStep::Autosave), "autosave");
    EXPECT_STREQ(perf_step_name(PerfStep::Count), "?");
    EXPECT_STREQ(perf_step_name(static_cast<PerfStep>(-1)), "?");
}

TEST(LogLimiter, AllowsOneEveryGap)
{
    LogLimiter limiter(10 * SECOND);
    uint32_t skipped = 99;

    EXPECT_TRUE(limiter.allow(0, &skipped));
    EXPECT_EQ(skipped, 0u);
    EXPECT_FALSE(limiter.allow(9900 * MS, &skipped));
    EXPECT_TRUE(limiter.allow(10 * SECOND, &skipped));
    EXPECT_EQ(skipped, 1u);
    EXPECT_FALSE(limiter.allow(11 * SECOND, nullptr));
    EXPECT_TRUE(limiter.allow(20 * SECOND, &skipped));
    EXPECT_EQ(skipped, 1u);
}

TEST(LogLimiter, TheFirstLineIsAllowedWheneverItComes)
{
    LogLimiter limiter(10 * SECOND);
    EXPECT_TRUE(limiter.allow(3 * SECOND, nullptr));
}

TEST(LogLimiter, APauseTwiceAsLongDoesNotWait)
{
    LogLimiter limiter(10);
    uint32_t skipped = 99;

    EXPECT_TRUE(limiter.allow(100, &skipped, 112));
    EXPECT_FALSE(limiter.allow(101, &skipped, 223));
    EXPECT_TRUE(limiter.allow(102, &skipped, 224));
    EXPECT_EQ(skipped, 1u);
    EXPECT_FALSE(limiter.allow(103, &skipped, 447));
    EXPECT_TRUE(limiter.allow(112, &skipped, 100)) << "Expected the gap to run from the last line.";
}

TEST_F(PerfText, ScreenBeforeTheFirstMinuteIsOverSaysSo)
{
    const PerfWindow window;
    PerfScreen screen;
    screen.boot = &window;

    EXPECT_TRUE(perf_screen(out, sizeof(out), screen));
    EXPECT_NE(std::string(out).find("Last minute\n\r  The first minute is not over yet.\n\r"), std::string::npos)
        << out;
}

// Adds one row, given as a header and values, to a day.
void add_row(PerfDay& day, std::string header, std::string row)
{
    perf_add_row_to_day(day, &header[0], &row[0]);
}

TEST_F(PerfText, DaysMatchTheSpec)
{
    PerfDay days[PERF_DAYS];
    for (int i = 0; i < PERF_DAYS; ++i) {
        days[i].when = FIVE_IN_THE_MORNING + i * 24 * 3600;
    }
    const std::string header = "pulses\tslow\tplayers_avg\tplayers_most\tserver_cpu_avg\tserver_cpu_worst"
                               "\tgame_cpu_avg\tgame_cpu_worst\tmemory_kb\tnet_typical_ms\tnet_worst_ms\tavg_ms"
                               "\tworst_ms\tlate\tlate_worst_ms\thangs\tlongest_hang_ms\tlog_write_ms\tlog_write_worst_ms\thost_took_ms\tdisk_wait_least_ms\tautosave_avg_ms"
                               "\tautosave_worst_ms\tautosave_runs\tmobs_avg_ms\tmobs_worst_ms\tmobs_runs\n";
    // Three quarters of the second day's time is its second row.
    add_row(days[1], header, "101\t1\t10.0\t12\t8.0\t35.0\t0.4\t0.6\t64512\t60\t210\t0.8\t310.0\t1\t850\t0\t0\t300\t5\t100\t1000\t85.0\t171.0\t1\t0.3\t290.0\t100\n");
    add_row(days[1], header, "303\t3\t14.0\t22\t12.0\t88.0\t0.4\t6.0\t64512\t-\t-\t0.4\t95.0\t2\t120\t1\t12400\t5100\t2590\t6100\t8800\t81.0\t120.0\t3\t0.3\t9.0\t300\n");
    add_row(days[2], header, "100\t0\t14.0\t21\t12.0\t40.0\t2.0\t7.0\t65536\t62\t240\t0.4\t182.0\t0\t0\t2\t7200\t0.3\t0.1\t300\t1200\t80.0\t160.0\t5\t0.3\t9.0\t100\n");

    EXPECT_TRUE(perf_days_screen(out, sizeof(out), days));
    EXPECT_STREQ(out,
        "LAST 3 DAYS                (average / worst)\n\r"
        "\n\r"
        "                Sat Dec 19        Sun Dec 20        Today so far\n\r"
        "  Players       -                 13 / 22           14 / 21\n\r"
        "  Server CPU    -                 11% / 88%         12% / 40%\n\r"
        "  Game CPU      -                 0.4% / 6%         2% / 7%\n\r"
        "  Game memory   -                 63 / 63 MB        64 / 64 MB\n\r"
        "  Network       -                 60 / 210ms        62 / 240ms\n\r"
        "  Pulses        -                 0.5 / 310ms       0.4 / 182ms\n\r"
        "  Log writes    -                 worst 2590ms      worst 0.1ms\n\r"
        "  Slow pulses   -                 4                 0\n\r"
        "  Late wake-ups -                 3, worst 850ms    0\n\r"
        "  Hangs         -                 1, worst 12s      2, worst 7200ms\n\r"
        "  Host took     -                 6.2s              0.3s\n\r"
        "  Disk wait     -                 9.8s              1.2s\n\r"
        "\n\r"
        "  Slow steps\n\r"
        "  mobs                            0.3 / 290ms\n\r"
        "  autosave                        82 / 171ms        80 / 160ms\n\r");
}

TEST_F(PerfText, DamagedRowsAreLeftOutOfTheDay)
{
    PerfDay days[PERF_DAYS];
    add_row(days[2], "pulses\tslow\tplayers_avg\tplayers_most\tavg_ms\tworst_ms\n", "100\t0\tnan\t-5\tabc\t1e300\n");
    add_row(days[2], "pulses\tslow\tplayers_avg\n", "100\n");
    add_row(days[2], "", "");
    add_row(days[2], std::string(500, '\t'), std::string(500, '\t'));
    perf_add_row_to_day(days[2], nullptr, nullptr);

    EXPECT_FALSE(days[2].players.known);
    EXPECT_FALSE(days[2].pulses.known);
    EXPECT_TRUE(perf_days_screen(out, sizeof(out), days));
    EXPECT_EQ(std::string(out).find("Slow steps"), std::string::npos) << out;
}

TEST_F(PerfText, DaysWithHugeNumbersFitTheScreen)
{
    PerfDay days[PERF_DAYS];
    for (PerfDay& day : days) {
        for (PerfDayFigure* figure : { &day.players, &day.server_cpu, &day.game_cpu, &day.memory_kb, &day.network,
                 &day.pulses, &day.log_writes, &day.steps[0], &day.slow, &day.late, &day.hangs }) {
            *figure = PerfDayFigure { true, 99999, 1, 99999 };
        }
    }
    ASSERT_TRUE(perf_days_screen(out, sizeof(out), days));
    std::istringstream lines(out);
    for (std::string line; std::getline(lines, line);) {
        EXPECT_LE(line.size(), SCREEN_COLUMNS + 1) << line;
    }
}

TEST_F(PerfText, LogWritesShowTheDaysLongestOne)
{
    PerfDay days[PERF_DAYS];
    const std::string header = "pulses\tlog_write_ms\tlog_write_worst_ms\n";
    add_row(days[2], header, "14400\t30\t5\n");
    add_row(days[2], header, "14400\t10\t20\n");

    EXPECT_TRUE(perf_days_screen(out, sizeof(out), days));
    EXPECT_NE(std::string(out).find("worst 20ms\n\r"), std::string::npos) << out;
}

TEST_F(PerfText, ALongCauseOfTheWorstPulseWrapsWithinTheScreen)
{
    PerfWindow window;
    PulseSample sample = {};
    sample.total_us = 310 * MS;
    set_step(sample, PerfStep::Mobs, 306 * MS);
    window.add(sample, FIVE_IN_THE_MORNING);
    PerfPulseReport report = report_of(sample);
    PerfAction& action = report.actions[static_cast<int>(PerfStep::Mobs)];
    action.step = PerfStep::Mobs;
    action.took_us = 300 * MS;
    action.mob = 12345;
    action.script = script_run(56789, 250 * MS);
    action.command = "say";
    action.command_us = 20 * MS;
    PerfScreen screen;
    screen.boot = &window;
    screen.worst = &report;

    EXPECT_TRUE(perf_screen(out, sizeof(out), screen));
    EXPECT_NE(std::string(out).find("  Worst pulse   Dec 19 05:00, mobs 306ms (mob #12345 took 300ms, script #56789\n\r"
                                    "                took 250ms, command say took 20ms)\n\r"),
        std::string::npos)
        << out;
}
