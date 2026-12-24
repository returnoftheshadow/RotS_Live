#include "../perf_monitor.h"

#include "../comm.h"
#include "../db.h"
#include "../game_boot_options.h"
#include "../game_heartbeat.h"
#include "../game_tick_schedule.h"
#include "../handler.h"
#include "../interpre.h"
#include "rots/clocks/system_clock.h"
#include "rots/pulse_timing/perf_stats.h"
#include "../structs.h"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using namespace rots::pulse_timing;
using rots::boot_options::OptionId;

extern struct descriptor_data* descriptor_list;
extern struct char_data* combat_list;
extern struct command_info cmd_info[MAX_CMD_LIST];
extern int has_proxy;
void assign_command_pointers(void);

namespace {
constexpr int64_t MS = 1000;
constexpr int64_t SECOND = 1000000;
// 2026-12-19 05:00:00 UTC.
constexpr time_t FIVE_IN_THE_MORNING = 1797656400;

// What the fake clock shows; tests move these by hand.
int64_t fake_steady_us = 0;
int64_t fake_cpu_us = 0;
time_t fake_wall = 0;

int64_t read_fake_steady() { return fake_steady_us; }
int64_t read_fake_cpu() { return fake_cpu_us; }
time_t read_fake_wall() { return fake_wall; }
const PerfClock FAKE_CLOCK = { read_fake_steady, read_fake_cpu, read_fake_wall };

// A time as the timer's own log shows it.
std::string local_text(time_t when)
{
    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", localtime(&when));
    return text;
}

// Gives each test a monitor with nothing timed yet, a clock it moves by hand, the timer switched
// on and nobody connected.
class PerfMonitor : public testing::Test {
protected:
    void SetUp() override
    {
        previous_descriptor_list = descriptor_list;
        descriptor_list = nullptr;
        previous_combat_list = combat_list;
        combat_list = nullptr;
        previous_option = game_boot_options.running(OptionId::PERF_TIMER);
        game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
        previous_has_proxy = has_proxy;
        has_proxy = 0;
        char folder[] = "/tmp/perf_monitor_XXXXXX";
        ASSERT_NE(mkdtemp(folder), nullptr);
        history_folder = folder;
        history_path = history_folder + "/perf_history";
        perf_set_history_path_for_tests(history_path.c_str());
        log_path = history_folder + "/perf_log";
        perf_set_log_path_for_tests(log_path.c_str());
        fake_steady_us = 1000 * SECOND;
        fake_cpu_us = 0;
        fake_wall = FIVE_IN_THE_MORNING;
        perf_set_clock_for_tests(&FAKE_CLOCK);
        perf_reset_for_tests();
    }

    void TearDown() override
    {
        perf_reset_for_tests();
        perf_set_clock_for_tests(nullptr);
        perf_set_history_path_for_tests(nullptr);
        perf_set_log_path_for_tests(nullptr);
        perf_set_quality_reader_for_tests(nullptr);
        remove(history_path.c_str());
        remove(log_path.c_str());
        rmdir(history_folder.c_str());
        has_proxy = previous_has_proxy;
        game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, previous_option);
        descriptor_list = previous_descriptor_list;
        combat_list = previous_combat_list;
    }

    // Runs one pulse whose only step takes duration_us, and returns what it logged.
    std::string run_pulse(PerfStep step, int64_t duration_us)
    {
        testing::internal::CaptureStderr();
        perf_begin_pulse();
        fake_steady_us += duration_us;
        perf_end_step(step);
        perf_end_pulse();
        return testing::internal::GetCapturedStderr();
    }

    // Runs one pulse in which a typed line takes duration_us and runs the given commands, in
    // order; returns what it logged.
    std::string run_command_pulse(int64_t duration_us, std::initializer_list<int> commands)
    {
        testing::internal::CaptureStderr();
        perf_begin_pulse();
        perf_begin_command();
        for (const int command_number : commands) {
            perf_note_command(command_number);
        }
        fake_steady_us += duration_us;
        perf_end_command();
        perf_end_step(PerfStep::COMMANDS);
        perf_end_pulse();
        return testing::internal::GetCapturedStderr();
    }

    // The history file's lines, the header first.
    std::vector<std::string> history_lines() const { return lines_of(history_path); }

    static std::vector<std::string> lines_of(const std::string& path)
    {
        std::ifstream file(path);
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(file, line)) {
            lines.push_back(line);
        }
        return lines;
    }

    // One column of a history line, by its name in the header.
    std::string column(const std::string& name, size_t line_number) const
    {
        const std::vector<std::string> lines = history_lines();
        if (line_number >= lines.size()) {
            return "(no such line)";
        }
        std::istringstream names(lines[0]);
        std::istringstream values(lines[line_number]);
        std::string one_name;
        std::string value;
        while (std::getline(names, one_name, '\t') && std::getline(values, value, '\t')) {
            if (one_name == name) {
                return value;
            }
        }
        return "(no such column)";
    }

    std::string history_folder;
    std::string history_path;
    std::string log_path;

private:
    int previous_has_proxy = 0;
    descriptor_data* previous_descriptor_list = nullptr;
    char_data* previous_combat_list = nullptr;
    int previous_option = 0;
};

// The number of the command called name, as the command table numbers them; 0 if there is none.
int number_of_command(const std::string& name)
{
    for (int number = 1; number <= MAX_CMD_LIST; ++number) {
        const char* found = perf_command_name(number);
        if (found != nullptr && name == found) {
            return number;
        }
    }
    return 0;
}

int count_lines_with(const std::string& text, const std::string& wanted)
{
    int count = 0;
    for (size_t at = text.find(wanted); at != std::string::npos; at = text.find(wanted, at + 1)) {
        ++count;
    }
    return count;
}

// A schedule on which only combat is due.
class CombatOnlySchedule : public GameTickSchedule {
public:
    [[nodiscard]] WorldPass next_pass() override
    {
        WorldPass world_pass;
        world_pass.run_violence = true;
        return world_pass;
    }
};
} // namespace

TEST_F(PerfMonitor, APulseIsCountedWithItsStep)
{
    run_pulse(PerfStep::AUTOSAVE, 40 * MS);

    const PerfWindow& window = perf_since_boot();
    EXPECT_EQ(window.pulses(), 1u);
    EXPECT_EQ(window.worst_us(), 40 * MS);
    EXPECT_EQ(window.worst_when(), FIVE_IN_THE_MORNING);
    EXPECT_EQ(window.step_worst_us(PerfStep::AUTOSAVE), 40 * MS);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::MOBS));
}

TEST_F(PerfMonitor, CallsWithNoOpenPulseDoNothing)
{
    perf_end_step(PerfStep::MOBS);
    perf_begin_command();
    perf_note_command(1);
    perf_end_command();
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().pulses(), 0u);
}

TEST_F(PerfMonitor, AStepEndedTwiceAddsUpWithinThePulse)
{
    perf_begin_pulse();
    fake_steady_us += 2 * MS;
    perf_end_step(PerfStep::CONNECTIONS);
    fake_steady_us += 5 * MS;
    perf_end_step(PerfStep::INPUT);
    fake_steady_us += 3 * MS;
    perf_end_step(PerfStep::CONNECTIONS);
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::CONNECTIONS), 5 * MS);
    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::INPUT), 5 * MS);
    EXPECT_EQ(perf_since_boot().worst_us(), 10 * MS);
}

TEST_F(PerfMonitor, ABadStepIsIgnored)
{
    perf_begin_pulse();
    fake_steady_us += 2 * MS;
    perf_end_step(PerfStep::COUNT);
    perf_end_step(static_cast<PerfStep>(-1));
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().worst_us(), 2 * MS);
}

TEST_F(PerfMonitor, SlowPulseLogsOneLine)
{
    EXPECT_EQ(run_pulse(PerfStep::MOBS, 99 * MS), "");

    const std::string logged = run_pulse(PerfStep::AUTOSAVE, 182 * MS);
    EXPECT_EQ(count_lines_with(logged, "PERF:"), 1) << logged;
    EXPECT_NE(logged.find("PERF: slow pulse 182ms (cpu 0ms): autosave 182ms; 0 playing"),
        std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, SlowLinesAreLimitedButStillCounted)
{
    run_pulse(PerfStep::AUTOSAVE, 182 * MS);
    EXPECT_EQ(run_pulse(PerfStep::AUTOSAVE, 182 * MS), "");
    fake_steady_us += 10 * SECOND;

    const std::string logged = run_pulse(PerfStep::AUTOSAVE, 182 * MS);
    EXPECT_NE(logged.find("; 1 more slow pulses not logged"), std::string::npos) << logged;
    EXPECT_EQ(perf_since_boot().slow(), 3u);
}

TEST_F(PerfMonitor, ANestedCommandKeepsTheTypedCommandsName)
{
    const int force = number_of_command("force");
    const int look = number_of_command("look");
    ASSERT_GT(force, 0);
    ASSERT_GT(look, 0);

    const std::string logged = run_command_pulse(150 * MS, { force, look });

    EXPECT_NE(logged.find("commands 150ms (force)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ATypedLineThatIsNoCommandHasNoName)
{
    const std::string logged = run_command_pulse(150 * MS, {});

    EXPECT_NE(logged.find("commands 150ms (shaping, text or menu)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, TheSlowestCommandOfThePulseIsNamed)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    const int numbers[] = { number_of_command("look"), number_of_command("who"), number_of_command("score") };
    const int64_t durations[] = { 10 * MS, 120 * MS, 20 * MS };
    for (int i = 0; i < 3; ++i) {
        perf_begin_command();
        perf_note_command(numbers[i]);
        fake_steady_us += durations[i];
        perf_end_command();
    }
    perf_end_step(PerfStep::COMMANDS);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("commands 150ms (who)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ACommandNotedOutsideATypedLineIsNotNamed)
{
    // A delayed action runs its command before anything typed.
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_note_command(number_of_command("look"));
    perf_end_step(PerfStep::DELAYED);
    perf_begin_command();
    fake_steady_us += 150 * MS;
    perf_end_command();
    perf_end_step(PerfStep::COMMANDS);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("(shaping, text or menu)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, CommandNumbersOutsideTheTableHaveNoName)
{
    EXPECT_STREQ(perf_command_name(1), "north");
    for (const int number : { 0, -1, MAX_CMD_LIST, 100000 }) {
        EXPECT_EQ(perf_command_name(number), nullptr) << number;
    }
}

TEST_F(PerfMonitor, SwitchedOffNothingIsTimed)
{
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);

    EXPECT_EQ(run_pulse(PerfStep::AUTOSAVE, 182 * MS), "");
    EXPECT_EQ(perf_since_boot().pulses(), 0u);
}

TEST_F(PerfMonitor, SwitchedOffMidPulseThatPulseFinishes)
{
    perf_begin_pulse();
    fake_steady_us += 5 * MS;
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    perf_end_step(PerfStep::MOBS);
    perf_end_pulse();
    run_pulse(PerfStep::MOBS, 5 * MS);

    EXPECT_EQ(perf_since_boot().pulses(), 1u);
}

TEST_F(PerfMonitor, AHangIsLoggedAndLeftOutOfTheNumbers)
{
    run_pulse(PerfStep::MOBS, 3 * MS);
    // The slow line limit does not hide a hang.
    run_pulse(PerfStep::AUTOSAVE, 182 * MS);

    const std::string logged = run_pulse(PerfStep::MOBS, 7200 * MS);

    EXPECT_NE(logged.find("PERF: game was stuck for 7200ms, then carried on"), std::string::npos)
        << logged;
    EXPECT_EQ(perf_since_boot().hangs(), 1u);
    EXPECT_EQ(perf_since_boot().pulses(), 2u);
    EXPECT_EQ(perf_since_boot().worst_us(), 182 * MS);
}

TEST_F(PerfMonitor, AStuckPulseIsReportedWhileItIsStuck)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_end_step(PerfStep::DELAYED);
    perf_enter_step(PerfStep::COMMANDS);
    perf_begin_command();
    {
        PerfCommandScope typed(number_of_command("force"));
        PerfScriptScope script(PerfScriptKind::SCRIPT, 2709);
        script.at_line(12);
        perf_stuck_alarm(SIGALRM);
        perf_stuck_alarm(SIGALRM);
    }
    perf_end_command();
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(count_lines_with(logged, "game is stuck"), 1) << logged;
    EXPECT_NE(logged.find("command force, script #2709 line 12, in step: commands"),
        std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, AStuckLineNamesTheStepTheGameIsInNotTheOneBefore)
{
    for (const PerfStep step : { PerfStep::ZONES, PerfStep::COMBAT, PerfStep::AUTOSAVE }) {
        testing::internal::CaptureStderr();
        perf_begin_pulse();
        perf_end_step(PerfStep::OTHER);
        perf_enter_step(step);
        perf_stuck_alarm(SIGALRM);
        perf_end_step(step);
        perf_end_pulse();

        const std::string logged = testing::internal::GetCapturedStderr();
        EXPECT_NE(logged.find(std::string("in step: ") + perf_step_name(step)), std::string::npos)
            << logged;
    }
}

TEST_F(PerfMonitor, AStuckLineAfterAStepHasEndedIsInOther)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::COMBAT);
    perf_end_step(PerfStep::COMBAT);
    perf_stuck_alarm(SIGALRM);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("in step: other"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ADelayedCommandIsNamedWhileItRunsAndNotAfter)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::DELAYED);
    {
        PerfCommandScope delayed(number_of_command("cast"));
        {
            PerfCommandScope inner(number_of_command("look"));
        }
        perf_stuck_alarm(SIGALRM);
    }
    perf_end_pulse();
    std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("command cast, in step: delayed"), std::string::npos) << logged;

    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::MOBS);
    perf_stuck_alarm(SIGALRM);
    perf_end_pulse();
    logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(logged.find("command"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AStuckLineShowsTheTime)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_stuck_alarm(SIGALRM);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    const time_t now = time(nullptr);
    char hour_now[8];
    strftime(hour_now, sizeof(hour_now), "%H:", localtime(&now));
    EXPECT_NE(logged.find(std::string(hour_now)), std::string::npos) << logged;
    EXPECT_NE(logged.find(" :: PERF: game is stuck"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ANestedScriptGivesTheOuterOnesPlaceBack)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    PerfScriptScope outer(PerfScriptKind::SCRIPT, 100);
    outer.at_line(3);
    {
        PerfScriptScope inner(PerfScriptKind::MOB_PROGRAM, 1540);
        inner.at_line(15);
    }
    perf_stuck_alarm(SIGALRM);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("script #100 line 3"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, NoPulseMeansNothingIsStuck)
{
    testing::internal::CaptureStderr();
    perf_stuck_alarm(SIGALRM);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");

    run_pulse(PerfStep::MOBS, 1 * MS);
    testing::internal::CaptureStderr();
    perf_stuck_alarm(SIGALRM);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
}

TEST_F(PerfMonitor, TheAlarmIsSetOnlyWhileAPulseRuns)
{
    perf_begin_pulse();
    EXPECT_GT(alarm(0), 0u);
    perf_begin_pulse();
    perf_end_pulse();
    EXPECT_EQ(alarm(0), 0u);

    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    perf_begin_pulse();
    EXPECT_EQ(alarm(0), 0u);
}

TEST_F(PerfMonitor, TheSwitchIsOnUnlessChangedAndNeedsNoReboot)
{
    EXPECT_STREQ(spec_for(OptionId::PERF_TIMER).name, "perf_timer");
    EXPECT_EQ(rots::boot_options::defaults()[OptionId::PERF_TIMER], 1);
    EXPECT_FALSE(spec_for(OptionId::PERF_TIMER).waits_for_reboot);
}

TEST_F(PerfMonitor, TheHeartbeatChargesOnlyTheUpdatesThatRan)
{
    const std::shared_ptr<GameTickSchedule> schedule = std::make_shared<CombatOnlySchedule>();
    const rots::clocks::SystemClock clock;
    GameHeartbeat heartbeat(schedule, clock);

    perf_begin_pulse();
    heartbeat.run_pass();
    perf_end_pulse();

    const PerfWindow& window = perf_since_boot();
    EXPECT_TRUE(window.step_ever_ran(PerfStep::COMBAT));
    EXPECT_TRUE(window.step_ever_ran(PerfStep::MSDP));
    EXPECT_TRUE(window.step_ever_ran(PerfStep::OTHER));
    for (const PerfStep step : { PerfStep::ZONES, PerfStep::MOBS, PerfStep::HOURLY, PerfStep::FAST, PerfStep::AUTOSAVE }) {
        EXPECT_FALSE(window.step_ever_ran(step)) << static_cast<int>(step);
    }
}

TEST_F(PerfMonitor, TheRealClockNeverGoesBack)
{
    perf_set_clock_for_tests(nullptr);
    for (int i = 0; i < 1000; ++i) {
        perf_begin_pulse();
        perf_end_step(PerfStep::OTHER);
        perf_end_pulse();
    }

    EXPECT_EQ(perf_since_boot().pulses(), 1000u);
    EXPECT_LT(perf_since_boot().average_us(), 5 * MS);
}

TEST_F(PerfMonitor, ARowIsWrittenWhenTheHourChanges)
{
    for (int i = 0; i < 480; ++i) {
        run_pulse(PerfStep::COMBAT, 2 * MS);
    }
    EXPECT_TRUE(history_lines().empty());

    fake_wall += 3600;
    run_pulse(PerfStep::COMBAT, 2 * MS);

    ASSERT_EQ(history_lines().size(), 2u);
    EXPECT_EQ(column("pulses", 1), "480");
    EXPECT_EQ(column("minutes", 1), "2");
    EXPECT_EQ(column("avg_ms", 1), "2.000");
    EXPECT_EQ(column("combat_worst_ms", 1), "2.000");
    EXPECT_EQ(perf_since_boot().pulses(), 481u);

    fake_wall += 3600;
    run_pulse(PerfStep::COMBAT, 2 * MS);

    ASSERT_EQ(history_lines().size(), 3u) << "Expected one header only.";
    EXPECT_EQ(column("pulses", 2), "1");
}

TEST_F(PerfMonitor, AClockThatJumpsWritesOneRow)
{
    for (const time_t jump : { time_t(-7200), time_t(5 * 3600) }) {
        const size_t lines_before = history_lines().size();
        run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_wall += jump;
        run_pulse(PerfStep::COMBAT, 2 * MS);
        const size_t lines_after = history_lines().size();
        run_pulse(PerfStep::COMBAT, 2 * MS);

        EXPECT_EQ(history_lines().size(), lines_after);
        EXPECT_EQ(lines_after, lines_before == 0 ? 2u : lines_before + 1);
    }
}

TEST_F(PerfMonitor, FinishWritesThePartHourOnce)
{
    for (int i = 0; i < 240; ++i) {
        run_pulse(PerfStep::COMBAT, 2 * MS);
    }

    perf_finish();
    perf_finish();

    ASSERT_EQ(history_lines().size(), 2u);
    EXPECT_EQ(column("minutes", 1), "1");
}

TEST_F(PerfMonitor, FinishWithNothingTimedWritesNothing)
{
    perf_finish();
    EXPECT_TRUE(history_lines().empty());
}

TEST_F(PerfMonitor, AHangIsInTheHoursHangColumnsOnly)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    run_pulse(PerfStep::COMBAT, 7200 * MS);
    perf_finish();

    EXPECT_EQ(column("hangs", 1), "1");
    EXPECT_EQ(column("longest_hang_ms", 1), "7200.000");
    EXPECT_EQ(column("worst_ms", 1), "2.000");
    EXPECT_EQ(column("pulses", 1), "1");
}

TEST_F(PerfMonitor, AHistoryFileThatCannotBeWrittenIsLoggedOnce)
{
    for (const std::string& path : { history_folder + "/missing/perf_history", std::string("/dev/full") }) {
        perf_reset_for_tests();
        perf_set_history_path_for_tests(path.c_str());
        std::string logged;
        for (int hour = 0; hour < 3; ++hour) {
            logged += run_pulse(PerfStep::COMBAT, 2 * MS);
            fake_wall += 3600;
        }
        EXPECT_EQ(count_lines_with(logged, "SYSERR"), 1) << path << ": " << logged;
        EXPECT_EQ(perf_since_boot().pulses(), 3u);
    }
}

TEST_F(PerfMonitor, SlowAndHungPulsesAreAlsoKeptInTheTimersOwnLog)
{
    run_pulse(PerfStep::MOBS, 3 * MS);
    run_pulse(PerfStep::AUTOSAVE, 182 * MS);
    fake_wall += 24 * 3600;
    run_pulse(PerfStep::MOBS, 7200 * MS);

    const std::vector<std::string> kept = lines_of(log_path);
    ASSERT_EQ(kept.size(), 2u);
    EXPECT_EQ(kept[0].find(local_text(FIVE_IN_THE_MORNING) + " :: PERF: slow pulse 182ms"), 0u) << kept[0];
    EXPECT_EQ(kept[1].find(local_text(FIVE_IN_THE_MORNING + 24 * 3600) + " :: PERF: game was stuck for 7200ms"), 0u)
        << kept[1];
}

TEST_F(PerfMonitor, AStuckLineIsKeptInTheTimersOwnLogWithItsDate)
{
    testing::internal::CaptureStderr();
    const time_t before = time(nullptr);
    perf_begin_pulse();
    perf_stuck_alarm(SIGALRM);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    const std::vector<std::string> kept = lines_of(log_path);
    ASSERT_EQ(kept.size(), 1u);
    EXPECT_EQ(kept[0] + "\n", logged);
    EXPECT_GE(kept[0].substr(0, 19), local_text(before));
    EXPECT_LE(kept[0].substr(0, 19), local_text(time(nullptr)));
}

TEST_F(PerfMonitor, ALogFileThatCannotBeWrittenIsLoggedOnceAndTheGameLogStillHasTheLines)
{
    for (const std::string& path : { history_folder + "/missing/perf_log", std::string("/dev/full") }) {
        perf_reset_for_tests();
        perf_set_log_path_for_tests(path.c_str());
        std::string logged;
        for (int i = 0; i < 3; ++i) {
            logged += run_pulse(PerfStep::COMBAT, 6000 * MS);
        }
        EXPECT_EQ(count_lines_with(logged, "SYSERR"), 1) << path << ": " << logged;
        EXPECT_EQ(count_lines_with(logged, "PERF: game was stuck"), 3) << path << ": " << logged;
    }
}

TEST_F(PerfMonitor, BuildAndMemoryAreRead)
{
    EXPECT_STRNE(perf_build_text(), "unknown");
    EXPECT_GT(perf_memory_kb(), 1000);
}

namespace {
// count readings, the first slowed of them well above their usual time.
std::vector<PlayerReading> readings_with_slowed(int count, int slowed)
{
    std::vector<PlayerReading> readings;
    for (int i = 0; i < count; ++i) {
        readings.push_back({ i < slowed ? 310 : 60, 60, 20 });
    }
    return readings;
}

bool is_slow(int count, int slowed)
{
    const std::vector<PlayerReading> readings = readings_with_slowed(count, slowed);
    return perf_network_is_slow(perf_judge_network(readings.data(), count));
}
} // namespace

TEST(PerfNetworkJudge, ManyPlayersSlowingTogetherIsSlow)
{
    EXPECT_TRUE(is_slow(14, 9));
    EXPECT_TRUE(is_slow(6, 3));
    EXPECT_TRUE(is_slow(3, 3));
    EXPECT_FALSE(is_slow(2, 2)) << "Fewer than three players.";
    EXPECT_FALSE(is_slow(7, 3)) << "Fewer than half.";
    EXPECT_FALSE(is_slow(14, 1));
    EXPECT_FALSE(is_slow(0, 0));
}

TEST(PerfNetworkJudge, TypicalWorstAndUsual)
{
    const PlayerReading readings[] = { { 900, 70, 20 }, { 310, 60, 20 }, { 50, 50, 20 } };

    const PerfNetwork network = perf_judge_network(readings, 3);

    EXPECT_TRUE(network.available);
    EXPECT_EQ(network.playing, 3);
    EXPECT_EQ(network.slowed, 2);
    EXPECT_EQ(network.typical_ms, 310);
    EXPECT_EQ(network.worst_ms, 900);
    EXPECT_EQ(network.usual_ms, 60);
}

TEST(PerfNetworkJudge, SlowedStartsAtExactlyAHundredAboveUsual)
{
    const PlayerReading just_under = { 159, 60, 20 };
    const PlayerReading at_the_mark = { 160, 60, 20 };
    EXPECT_EQ(perf_judge_network(&just_under, 1).slowed, 0);
    EXPECT_EQ(perf_judge_network(&at_the_mark, 1).slowed, 1);
}

TEST(PerfNetworkJudge, ANewPlayerHasNoUsualTimeYet)
{
    const PlayerReading fourth_reading = { 900, 60, 4 };
    const PlayerReading fifth_reading = { 900, 60, 5 };
    EXPECT_EQ(perf_judge_network(&fourth_reading, 1).slowed, 0);
    EXPECT_EQ(perf_judge_network(&fifth_reading, 1).slowed, 1);
}

TEST(PerfNetworkJudge, NobodyPlayingIsAllZero)
{
    const PerfNetwork network = perf_judge_network(nullptr, 0);
    EXPECT_EQ(network.typical_ms, 0);
    EXPECT_EQ(network.worst_ms, 0);
}

TEST_F(PerfMonitor, ConnectionsThatCannotBeReadAreSkipped)
{
    // A handle no longer open, as when a connection dies before the reading.
    int ends[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, ends), 0);
    close(ends[0]);
    close(ends[1]);
    descriptor_data connection = {};
    connection.descriptor = ends[0];
    connection.connected = CON_PLYNG;
    descriptor_list = &connection;

    for (int minute = 0; minute < 3; ++minute) {
        EXPECT_EQ(run_pulse(PerfStep::COMBAT, 2 * MS), "");
        fake_steady_us += 60 * SECOND;
    }

    EXPECT_FALSE(perf_network_now().available);
    EXPECT_EQ(connection.perf_readings, 0);
    descriptor_list = nullptr;
}

namespace {
// What the fake reader reports for each handle.
rots_net::ConnectionQuality fake_quality[3];

bool read_fake_quality(SocketType handle, rots_net::ConnectionQuality* out_quality)
{
    *out_quality = fake_quality[handle - 1];
    return true;
}
} // namespace

TEST_F(PerfMonitor, AReadingTakesEachPlayersRoundTripAndNewlyResentPackets)
{
    perf_set_quality_reader_for_tests(read_fake_quality);
    descriptor_data connections[3] = {};
    for (int i = 0; i < 3; ++i) {
        connections[i].descriptor = i + 1;
        connections[i].connected = CON_PLYNG;
        connections[i].next = i < 2 ? &connections[i + 1] : nullptr;
    }
    descriptor_list = connections;
    fake_quality[0] = { 80000, 10, false };
    fake_quality[1] = { 40000, 5, false };
    fake_quality[2] = { 900000, 99, true }; // This machine's own: not a player's network.

    run_pulse(PerfStep::COMBAT, 2 * MS);
    EXPECT_EQ(perf_network_now().playing, 2);
    EXPECT_EQ(perf_network_now().worst_ms, 80);
    EXPECT_EQ(perf_network_now().resent, 0u) << "What was resent before the first reading is not counted.";
    EXPECT_EQ(connections[0].perf_usual_ms, 80);
    EXPECT_EQ(connections[2].perf_readings, 0);

    // A second later nothing is read; a minute later only what is new is counted.
    fake_quality[0] = { 160000, 12, false };
    fake_steady_us += SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    EXPECT_EQ(perf_network_now().worst_ms, 80);
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    EXPECT_EQ(perf_network_now().worst_ms, 160);
    EXPECT_EQ(perf_network_now().resent, 2u);
    EXPECT_EQ(connections[0].perf_usual_ms, 90) << "One part in eight of the way from 80 to 160.";

    perf_finish();
    EXPECT_EQ(column("players_most", 1), "3");
    EXPECT_EQ(column("net_worst_ms", 1), "160");
    EXPECT_EQ(column("net_resent", 1), "2");
    descriptor_list = nullptr;
}

TEST_F(PerfMonitor, AUsualTimeIsRoundedToTheNearestMillisecond)
{
    perf_set_quality_reader_for_tests(read_fake_quality);
    descriptor_data connection = {};
    connection.descriptor = 1;
    connection.connected = CON_PLYNG;
    descriptor_list = &connection;
    fake_quality[0] = { 80000, 0, false };
    run_pulse(PerfStep::COMBAT, 2 * MS);

    fake_quality[0] = { 87000, 0, false };
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);

    EXPECT_EQ(connection.perf_usual_ms, 81) << "80 and an eighth of 7 is 80.875.";
    descriptor_list = nullptr;
}

namespace {
// A reader that takes 30 ms, as a slow reading of the connections might.
bool read_quality_slowly(SocketType handle, rots_net::ConnectionQuality* out_quality)
{
    fake_steady_us += 30 * MS;
    return read_fake_quality(handle, out_quality);
}
} // namespace

TEST_F(PerfMonitor, TheTimersOwnWorkIsCountedAsOther)
{
    perf_set_quality_reader_for_tests(read_quality_slowly);
    descriptor_data connection = {};
    connection.descriptor = 1;
    connection.connected = CON_PLYNG;
    descriptor_list = &connection;
    fake_quality[0] = { 80000, 0, false };

    perf_begin_pulse();
    perf_enter_step(PerfStep::CONNECTIONS);
    fake_steady_us += 2 * MS;
    perf_end_step(PerfStep::CONNECTIONS);
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::CONNECTIONS), 2 * MS);
    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::OTHER), 30 * MS);
    EXPECT_EQ(perf_since_boot().worst_us(), 32 * MS);
    descriptor_list = nullptr;
}

TEST_F(PerfMonitor, PlayersSlowingTogetherAreLoggedOncePerTenMinutes)
{
    perf_set_quality_reader_for_tests(read_fake_quality);
    descriptor_data connections[3] = {};
    for (int i = 0; i < 3; ++i) {
        connections[i].descriptor = i + 1;
        connections[i].connected = CON_PLYNG;
        connections[i].next = i < 2 ? &connections[i + 1] : nullptr;
        fake_quality[i] = { 60000, 0, false };
    }
    descriptor_list = connections;
    std::string logged;
    for (int minute = 0; minute < 6; ++minute) {
        logged += run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_steady_us += 60 * SECOND;
    }
    EXPECT_EQ(logged, "");

    for (rots_net::ConnectionQuality& quality : fake_quality) {
        quality.round_trip_us = 900000;
    }
    for (int minute = 0; minute < 3; ++minute) {
        logged += run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_steady_us += 60 * SECOND;
    }

    EXPECT_EQ(count_lines_with(logged, "PERF: network slow for 3 of 3 playing: typical 900ms, usually 60ms"), 1) << logged;
    EXPECT_EQ(count_lines_with(logged, "PERF:"), 1) << logged;
    descriptor_list = nullptr;
}

TEST_F(PerfMonitor, BehindTheProxyTheNetworkIsNotAvailable)
{
    has_proxy = 1;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    EXPECT_FALSE(perf_network_now().available);
}

TEST_F(PerfMonitor, WithNobodyPlayingTheNetworkIsAvailable)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    EXPECT_TRUE(perf_network_now().available);
    EXPECT_EQ(perf_network_now().playing, 0);
}

namespace {
// An immortal whose screen the perf command's text lands on.
struct Viewer {
    Viewer()
    {
        character.desc = &connection;
        connection.character = &character;
        connection.output = connection.small_outbuf;
        connection.bufspace = SMALL_BUFSIZE - 1;
    }
    std::string screen() const { return connection.output; }

    char_data character {};
    descriptor_data connection {};
};

void type_perf(char_data& typist)
{
    char no_argument[] = "";
    do_perf(&typist, no_argument, nullptr, 0, 0);
}
} // namespace

TEST_F(PerfMonitor, PerfIsCommand256ForThoseWhoMayShapeScripts)
{
    assign_command_pointers();
    EXPECT_STREQ(perf_command_name(256), "perf");
    EXPECT_EQ(number_of_command("restyle"), 255);
    EXPECT_EQ(cmd_info[256].command_pointer, do_perf);
    EXPECT_EQ(cmd_info[256].minimum_level, LEVEL_GOD);
}

TEST_F(PerfMonitor, PerfShowsTheNumbers)
{
    Viewer viewer;
    run_pulse(PerfStep::AUTOSAVE, 182 * MS);

    type_perf(viewer.character);

    EXPECT_NE(viewer.screen().find("182ms worst"), std::string::npos) << viewer.screen();
    EXPECT_NE(viewer.screen().find("autosave"), std::string::npos) << viewer.screen();
}

TEST_F(PerfMonitor, PerfBeforeTheFirstPulse)
{
    Viewer viewer;
    type_perf(viewer.character);
    EXPECT_NE(viewer.screen().find("none timed yet"), std::string::npos) << viewer.screen();
}

TEST_F(PerfMonitor, PerfWhenSwitchedOff)
{
    Viewer viewer;
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    type_perf(viewer.character);
    EXPECT_EQ(viewer.screen(), "The performance timer is off (gameoptions perf_timer).\n\r");
}

TEST_F(PerfMonitor, PerfIgnoresMobs)
{
    Viewer viewer;
    SET_BIT(viewer.character.specials2.act, MOB_ISNPC);
    type_perf(viewer.character);
    EXPECT_EQ(viewer.screen(), "");
}
