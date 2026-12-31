#include "../perf_monitor.h"

#include "../comm.h"
#include "../db.h"
#include "../game_boot_options.h"
#include "../game_heartbeat.h"
#include "../game_tick_schedule.h"
#include "../handler.h"
#include "../interpre.h"
#include "../server_log.h"
#include "rots/log_writer/log_destination.h"
#include "rots/clocks/system_clock.h"
#include "rots/pulse_timing/perf_stats.h"
#include "../structs.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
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

// Added at every reading, to stand for time passing where a test cannot move the clock.
int64_t fake_steady_step_us = 0;
int64_t read_fake_steady() { return fake_steady_us += fake_steady_step_us; }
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
        // Nothing of the server can be read unless a test writes it.
        proc_path = history_folder + "/proc";
        perf_set_proc_path_for_tests(proc_path.c_str());
        fake_steady_us = 1000 * SECOND;
        fake_steady_step_us = 0;
        fake_cpu_us = 0;
        fake_wall = FIVE_IN_THE_MORNING;
        perf_set_clock_for_tests(&FAKE_CLOCK);
        perf_reset_for_tests();
        set_log_write_timer(&perf_log_write_timer()); // As the running game does.
    }

    void TearDown() override
    {
        set_log_write_timer(nullptr);
        perf_reset_for_tests();
        perf_set_clock_for_tests(nullptr);
        perf_set_history_path_for_tests(nullptr);
        perf_set_log_path_for_tests(nullptr);
        perf_set_quality_reader_for_tests(nullptr);
        perf_set_proc_path_for_tests(nullptr);
        remove((proc_path + "/stat").c_str());
        remove((proc_path + "/pressure/io").c_str());
        rmdir((proc_path + "/pressure").c_str());
        rmdir(proc_path.c_str());
        remove(history_path.c_str());
        remove(log_path.c_str());
        rmdir(history_folder.c_str());
        has_proxy = previous_has_proxy;
        game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, previous_option);
        descriptor_list = previous_descriptor_list;
        combat_list = previous_combat_list;
    }

    // Makes the server's counters read as these: clock ticks (100 a second) and microseconds.
    void write_server(long long user, long long idle, long long host, long long disk_us)
    {
        mkdir(proc_path.c_str(), 0700);
        mkdir((proc_path + "/pressure").c_str(), 0700);
        std::ofstream(proc_path + "/stat") << "cpu  " << user << " 0 0 " << idle << " 0 0 0 " << host
                                           << " 0 0\ncpu0 1 2 3 4 5 6 7 8 9 10\n";
        std::ofstream(proc_path + "/pressure/io") << "some avg10=0.02 avg60=0.03 avg300=0.00 total="
                                                  << disk_us << "\nfull avg10=0.00 total=1\n";
    }

    static std::chrono::steady_clock::time_point fake_time(int64_t steady_us)
    {
        return std::chrono::steady_clock::time_point(std::chrono::microseconds(steady_us));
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
    std::string proc_path;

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
    EXPECT_NE(logged.find("PERF: slow pulse 182ms (cpu 0ms): autosave 182ms; log writes 0ms; server unknown; 0 playing"),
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

    EXPECT_NE(logged.find("commands 150ms (force took 150ms)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ATypedLineThatIsNoCommandHasNoName)
{
    const std::string logged = run_command_pulse(150 * MS, {});

    EXPECT_NE(logged.find("commands 150ms (shaping, text or menu took 150ms)"), std::string::npos) << logged;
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
    EXPECT_NE(logged.find("commands 150ms (who took 120ms)"), std::string::npos) << logged;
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
    EXPECT_NE(logged.find("(shaping, text or menu took 150ms)"), std::string::npos) << logged;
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
        PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 2709);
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
    PerfTimedScriptScope outer(PerfScriptKind::SCRIPT, 100);
    outer.at_line(3);
    {
        PerfTimedScriptScope inner(PerfScriptKind::MOB_PROGRAM, 1540);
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

TEST_F(PerfMonitor, ALateStartIsCountedAndLogged)
{
    testing::internal::CaptureStderr();
    perf_note_wake(fake_time(fake_steady_us - 99 * MS));
    perf_note_wake(fake_time(fake_steady_us + 5 * MS));
    EXPECT_EQ(perf_since_boot().late(), 0u);
    perf_note_wake(fake_time(fake_steady_us - 850 * MS));
    perf_note_wake(fake_time(fake_steady_us - 200 * MS));
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(perf_since_boot().late(), 2u);
    EXPECT_EQ(perf_since_boot().late_worst_us(), 850 * MS);
    EXPECT_EQ(count_lines_with(logged, "PERF: woke"), 1) << logged;
    EXPECT_NE(logged.find("PERF: woke 850ms late; server unknown; 0 playing"), std::string::npos) << logged;
    EXPECT_EQ(lines_of(log_path).size(), 1u);
}

TEST_F(PerfMonitor, ALateStartIsNotCountedWhenSwitchedOff)
{
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    perf_note_wake(fake_time(fake_steady_us - 850 * MS));
    EXPECT_EQ(perf_since_boot().late(), 0u);
}

TEST_F(PerfMonitor, ASlowLineShowsWhatTheServerDidSinceTheLastMinute)
{
    write_server(1000, 9000, 50, 700000);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 20 * SECOND;
    write_server(1100, 10000, 134, 2700000);

    const std::string logged = run_pulse(PerfStep::ZONES, 850 * MS);
    EXPECT_NE(logged.find("server: host took 840ms, disk wait 2000ms or more in 20s;"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, TheHoursRowSumsTheServersMinutes)
{
    write_server(1000, 9000, 50, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    fake_cpu_us += 3 * SECOND;
    write_server(2000, 12000, 50, 1000000); // 1000 of 4000 ticks: 25%
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    fake_cpu_us += 6 * SECOND;
    write_server(5000, 12900, 150, 1500000); // 3000 of 4000 ticks: 75%
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(column("server_cpu_avg", 1), "50.0");
    EXPECT_EQ(column("server_cpu_worst", 1), "75.0");
    EXPECT_EQ(column("game_cpu_avg", 1), "7.5");
    EXPECT_EQ(column("game_cpu_worst", 1), "10.0");
    EXPECT_EQ(column("host_took_ms", 1), "1000");
    EXPECT_EQ(column("disk_wait_least_ms", 1), "1500");
    EXPECT_EQ(column("combat_runs", 1), "3");
    EXPECT_EQ(column("commit", 1), "unknown");
}

TEST_F(PerfMonitor, AServerThatCannotBeReadShowsDashes)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(column("server_cpu_avg", 1), "-");
    EXPECT_EQ(column("host_took_ms", 1), "-");
    EXPECT_EQ(column("disk_wait_least_ms", 1), "-");
}

TEST_F(PerfMonitor, DamagedServerFilesAreUnknown)
{
    write_server(1, 1, 1, 1);
    for (const std::string& text : { std::string(), std::string("cpu"), std::string("cpu 1 2 3\n"),
             std::string(5000, 'x') }) {
        std::ofstream(proc_path + "/stat") << text;
        std::ofstream(proc_path + "/pressure/io") << text;
        const PerfServerCounters counters = perf_read_server_counters();
        EXPECT_FALSE(counters.cpu_known) << text.substr(0, 20);
        EXPECT_FALSE(counters.disk_known) << text.substr(0, 20);
    }
}

TEST_F(PerfMonitor, TheRealServerCanBeRead)
{
    perf_set_proc_path_for_tests(nullptr);
    const PerfServerCounters counters = perf_read_server_counters();
    EXPECT_TRUE(counters.cpu_known);
    EXPECT_GT(counters.total_ticks, counters.busy_ticks);
}

TEST(PerfServer, ACounterThatWentBackOrIsMissingIsUnknown)
{
    PerfServerCounters before;
    before.cpu_known = before.disk_known = true;
    before.busy_ticks = 10;
    before.total_ticks = 100;
    before.disk_wait_us = 500;
    PerfServerCounters after = before;
    EXPECT_TRUE(perf_server_use(before, after, SECOND).cpu_known);
    EXPECT_TRUE(perf_server_use(before, after, SECOND).disk_known);

    after.busy_ticks = 9;
    after.disk_wait_us = 499;
    EXPECT_FALSE(perf_server_use(before, after, SECOND).cpu_known);
    EXPECT_FALSE(perf_server_use(before, after, SECOND).disk_known);
    EXPECT_FALSE(perf_server_use(PerfServerCounters(), before, SECOND).cpu_known);
}

// Runs a slow pulse in step with whatever work does, and returns its log line.
template <typename Work>
std::string slow_pulse_with(PerfStep step, Work work)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(step);
    work();
    perf_end_step(step);
    perf_end_pulse();
    return testing::internal::GetCapturedStderr();
}

TEST_F(PerfMonitor, TheSlowestActionIsNamedWithTheScriptItRan)
{
    const std::string logged = slow_pulse_with(PerfStep::MOBS, [] {
        {
            const PerfActionScope quick = PerfActionScope::for_mob(1);
            fake_steady_us += 5 * MS;
        }
        {
            const PerfActionScope slow = PerfActionScope::for_mob(1234, 32);
            {
                const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 566);
                fake_steady_us += 10 * MS;
            }
            {
                const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
                fake_steady_us += 100 * MS;
                const PerfTimedScriptScope inner(PerfScriptKind::SCRIPT, 568);
                fake_steady_us += 100 * MS;
            }
        }
        const PerfActionScope last = PerfActionScope::for_mob(2);
        fake_steady_us += 5 * MS;
    });
    EXPECT_NE(logged.find("mobs 220ms (mob #1234, program #32 took 210ms, script #567 took 200ms);"), std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, AProcedureWithoutANumberIsNotShown)
{
    const std::string logged = slow_pulse_with(PerfStep::MOBS, [] {
        const PerfActionScope turn = PerfActionScope::for_mob(1234, 0);
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("mobs 150ms (mob #1234 took 150ms);"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AScriptOutsideAnActionIsOneItself)
{
    const std::string logged = slow_pulse_with(PerfStep::COMBAT, [] {
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("combat 150ms (script #567 took 150ms);"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AnInnerMobsProgramDoesNotReplaceTheMobWhoseTurnItIs)
{
    for (const int64_t inner_us : { int64_t(500), 20 * MS }) {
        perf_reset_for_tests();
        const std::string logged = slow_pulse_with(PerfStep::MOBS, [inner_us] {
            const PerfActionScope turn = PerfActionScope::for_mob(1234);
            fake_steady_us += 300 * MS;
            PerfTimedScriptScope program(PerfScriptKind::MOB_PROGRAM, 5407);
            program.at_line(1102);
            fake_steady_us += inner_us;
        });
        const std::string expected = inner_us < MS
            ? "(mob #1234 took 300ms);"
            : "(mob #1234 took 320ms, program #1102 of mob #5407 took 20ms);";
        EXPECT_NE(logged.find(expected), std::string::npos) << logged;
    }
}

TEST_F(PerfMonitor, ATypedLineIsShownOnlyWithAScriptItRanItself)
{
    const std::string logged = slow_pulse_with(PerfStep::COMMANDS, [] {
        perf_begin_command(); // A shaping line, which runs no command.
        fake_steady_us += 100 * MS;
        perf_end_command();
        perf_begin_command();
        {
            const PerfCommandScope command(number_of_command("open"));
            const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
            fake_steady_us += 40 * MS;
        }
        perf_end_command();
    });
    EXPECT_NE(logged.find("commands 140ms (shaping, text or menu took 100ms);"), std::string::npos) << logged;

    perf_reset_for_tests();
    const std::string with_script = slow_pulse_with(PerfStep::COMMANDS, [] {
        perf_begin_command();
        {
            const PerfCommandScope command(number_of_command("open"));
            fake_steady_us += 10 * MS;
            const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
            fake_steady_us += 90 * MS;
        }
        perf_end_command();
    });
    EXPECT_NE(with_script.find("commands 100ms (open took 100ms, script #567 took 90ms);"), std::string::npos)
        << with_script;
}

TEST_F(PerfMonitor, AStallWhileTheTimerWritesItsOwnLineIsCountedAndLoggedOnce)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    fake_steady_us += 150 * MS;
    perf_end_step(PerfStep::ZONES);
    fake_steady_step_us = 60 * MS;
    perf_end_pulse();
    fake_steady_step_us = 0;
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_EQ(count_lines_with(logged, "PERF: writing the timer's own line took"), 1) << logged;
    EXPECT_EQ(count_lines_with(logged, "PERF:"), 2) << logged;
    EXPECT_EQ(perf_since_boot().late(), 2u) << "Expected the second line's stall to count too.";
    EXPECT_EQ(lines_of(log_path).size(), 2u);
}

TEST_F(PerfMonitor, WhatTheServerDidBeforeTheHourChangedIsInThatHoursRow)
{
    write_server(1000, 9000, 50, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 40 * SECOND;
    fake_wall += 3600;
    write_server(2000, 12000, 50, 4000000);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(column("disk_wait_least_ms", 1), "4000");
    EXPECT_EQ(column("server_cpu_avg", 1), "25.0");
    EXPECT_EQ(column("disk_wait_least_ms", 2), "0");
}

TEST_F(PerfMonitor, AMobProgramNamesItsMobAndProgram)
{
    const std::string logged = slow_pulse_with(PerfStep::DELAYED, [] {
        PerfTimedScriptScope program(PerfScriptKind::MOB_PROGRAM, 5407);
        program.at_line(1102);
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("delayed 150ms (mob #5407 took 150ms, program #1102 took 150ms);"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ADelayedActionNamesItsCommand)
{
    const int who = number_of_command("who");
    const std::string logged = slow_pulse_with(PerfStep::DELAYED, [who] {
        const PerfActionScope action = PerfActionScope::for_mob(-1);
        const PerfCommandScope command(who);
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("delayed 150ms (command who took 150ms);"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AnActionIsForgottenByTheNextPulse)
{
    slow_pulse_with(PerfStep::ZONES, [] {
        const PerfActionScope reset = PerfActionScope::for_zone(132);
        fake_steady_us += 90 * MS;
    });
    const std::string logged = slow_pulse_with(PerfStep::ZONES, [] { fake_steady_us += 150 * MS; });
    EXPECT_NE(logged.find("zones 150ms; log"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ActionsOutsideAPulseOrSwitchedOffDoNothing)
{
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    perf_begin_pulse();
    {
        const PerfActionScope reset = PerfActionScope::for_zone(132);
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
        const PerfCommandScope command(1);
        const PerfLogWriteScope write;
        fake_steady_us += 500 * MS;
    }
    perf_end_pulse();
    EXPECT_EQ(perf_since_boot().pulses(), 0u);
}

TEST_F(PerfMonitor, LogWritesAreTimedInThePulseAndTheHour)
{
    const std::string logged = slow_pulse_with(PerfStep::ZONES, [] {
        const PerfLogWriteScope write;
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("log writes 150ms;"), std::string::npos) << logged;
    {
        const PerfLogWriteScope between_pulses;
        fake_steady_us += 50 * MS;
    }
    perf_finish();
    EXPECT_EQ(column("log_write_ms", 1), "200.000");
    EXPECT_EQ(column("log_write_worst_ms", 1), "150.000");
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

void type_perf(char_data& typist, const char* typed = "")
{
    std::string argument = typed;
    do_perf(&typist, &argument[0], nullptr, 0, 0);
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

// The day the fake clock shows, counted back, as the history file writes dates.
std::string date_of(int days_ago)
{
    return local_text(fake_wall - days_ago * 24 * 3600).substr(0, 10);
}

TEST_F(PerfMonitor, PerfDaysAddsTheFileAndTheHourInProgress)
{
    std::ofstream(history_path) << "time\tbuild\tpulses\tslow\n"
                                << date_of(3) << " 23:00\tb\t100\t500\n"
                                << date_of(2) << " 00:00\tb\t100\t7\n"
                                << date_of(2) << " 23:00\tb\t100\t4\n"
                                << "damaged\n\n"
                                << date_of(0) << " 01:00\tb\t100\t2\n"
                                << date_of(-1) << " 01:00\tb\t100\t600\n";
    run_pulse(PerfStep::MOBS, 150 * MS);

    Viewer viewer;
    type_perf(viewer.character, " days");

    const std::string screen = viewer.screen();
    EXPECT_NE(screen.find("  Slow pulses   11                -                 3\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("  Slow steps\n\r  mobs"), std::string::npos) << screen;
    EXPECT_EQ(history_lines().size(), 8u) << "Expected looking to change nothing.";
}

TEST_F(PerfMonitor, PerfDaysReadsOnlyTheEndOfALongFile)
{
    {
        std::ofstream file(history_path);
        file << "time\tbuild\tpulses\tslow\n";
        for (int i = 0; i < 20000; ++i) {
            file << date_of(300) << " 01:00\tb\t100\t2\n";
        }
        file << date_of(1) << " 01:00\tb\t100\t9\n";
    }
    Viewer viewer;
    type_perf(viewer.character, "days");
    EXPECT_NE(viewer.screen().find("  Slow pulses   -                 9                 -\n\r"), std::string::npos)
        << viewer.screen();
}

TEST_F(PerfMonitor, PerfDaysWithoutAFileAndPerfWithAWrongWordAreSafe)
{
    Viewer viewer;
    type_perf(viewer.character, "days");
    EXPECT_NE(viewer.screen().find("LAST 3 DAYS"), std::string::npos) << viewer.screen();

    Viewer other;
    type_perf(other.character, "week");
    EXPECT_EQ(other.screen(), "Usage: perf\n\r       perf days\n\r");
}

TEST_F(PerfMonitor, PerfShowsTheLastWholeMinute)
{
    write_server(1000, 9000, 50, 0);
    std::ofstream(proc_path + "/meminfo") << "MemTotal:  4194304 kB\nMemFree:  100 kB\nMemAvailable:  2097152 kB\n";
    std::ofstream(proc_path + "/loadavg") << "0.19 0.10 0.05 1/200 1234\n";
    run_pulse(PerfStep::COMBAT, 3 * MS);
    fake_steady_us += 60 * SECOND;
    fake_cpu_us += 3 * SECOND;
    write_server(2000, 12000, 150, 40000);
    run_pulse(PerfStep::COMBAT, 9 * MS);

    Viewer viewer;
    type_perf(viewer.character);
    remove((proc_path + "/meminfo").c_str());
    remove((proc_path + "/loadavg").c_str());

    const std::string screen = viewer.screen();
    EXPECT_NE(screen.find("Whole server  CPU 24%, memory 2.0 of 4.0 GB, load 0.19\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("Game          CPU 5%"), std::string::npos) << screen;
    EXPECT_NE(screen.find("  Pulses        3.0ms average, 3.0ms worst\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("host took 1000ms, disk wait 40ms or more\n\r"), std::string::npos) << screen;
}

TEST_F(PerfMonitor, EveryBusyStepNamesItsOwnSlowestAction)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::COMMANDS);
    perf_begin_command();
    {
        const PerfCommandScope command(number_of_command("open"));
        fake_steady_us += 90 * MS;
    }
    perf_end_command();
    perf_end_step(PerfStep::COMMANDS);
    perf_enter_step(PerfStep::MOBS);
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1234);
        fake_steady_us += 3 * MS;
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 567);
        fake_steady_us += 85 * MS;
    }
    fake_steady_us += 7 * MS;
    perf_end_step(PerfStep::MOBS);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("mobs 95ms (mob #1234 took 88ms, script #567 took 85ms), commands 90ms (open took 90ms);"),
        std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, NewColumnsGetANewHeaderBelowTheOldRows)
{
    std::ofstream(history_path) << "time\tbuild\tpulses\tslow\n"
                                << date_of(1) << " 01:00\tb\t100\t2\n";
    for (int i = 0; i < 2; ++i) {
        run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_steady_us += 3600 * SECOND;
        fake_wall += 3600;
    }
    run_pulse(PerfStep::MOBS, 150 * MS);

    const std::vector<std::string> lines = history_lines();
    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_EQ(lines.size(), 5u) << "Expected the old header and row, one new header and two rows.";
    EXPECT_EQ(lines[2] + "\n", header);

    Viewer viewer;
    type_perf(viewer.character, "days");
    const std::string screen = viewer.screen();
    EXPECT_NE(screen.find("  Slow pulses   -                 2                 1\n\r"), std::string::npos) << screen;
    EXPECT_NE(screen.find("  Late wake-ups -                 -                 0\n\r"), std::string::npos) << screen;
}

TEST_F(PerfMonitor, AHistoryFileRemovedWhileTheGameRunsStartsAgainWithAHeader)
{
    for (int i = 0; i < 2; ++i) {
        run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_wall += 3600;
        run_pulse(PerfStep::COMBAT, 2 * MS);
        ASSERT_EQ(history_lines().size(), 2u);
        remove(history_path.c_str());
    }
}

TEST_F(PerfMonitor, PerfDaysFindsAHeaderFarFromTheFilesEnds)
{
    {
        std::ofstream file(history_path);
        file << "time\tbuild\tpulses\n";
        for (int i = 0; i < 200; ++i) {
            file << date_of(300) << " 01:00\tb\t100\n";
        }
        file << "time\tbuild\tpulses\tslow\n";
        for (int i = 0; i < 20000; ++i) {
            file << date_of(300) << " 01:00\tb\t100\t2\n";
        }
        file << date_of(1) << " 01:00\tb\t100\t9\n";
    }
    Viewer viewer;
    type_perf(viewer.character, "days");
    EXPECT_NE(viewer.screen().find("  Slow pulses   -                 9                 -\n\r"), std::string::npos)
        << viewer.screen();
}

TEST_F(PerfMonitor, ARowCutShortByAFullDiskDoesNotSpoilTheNextOne)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_wall += 3600;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    const std::vector<std::string> whole = history_lines();
    ASSERT_EQ(whole.size(), 2u);
    std::ofstream(history_path) << whole[0] << "\n"
                                << whole[1].substr(0, 60);
    fake_wall += 3600;
    run_pulse(PerfStep::COMBAT, 2 * MS);

    ASSERT_EQ(history_lines().size(), 3u);
    EXPECT_EQ(column("pulses", 2), "1");
    Viewer viewer;
    type_perf(viewer.character, "days");
    EXPECT_NE(viewer.screen().find("  Network       -                 -                 -\n\r"), std::string::npos)
        << viewer.screen();
}

TEST_F(PerfMonitor, AHeaderCutShortByAFullDiskIsWrittenAgain)
{
    std::ofstream(history_path) << "time\tbuild\tminu";
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    char header[PERF_TEXT_SIZE];
    ASSERT_TRUE(perf_history_header(header, sizeof(header)));
    ASSERT_EQ(history_lines().size(), 3u);
    EXPECT_EQ(history_lines()[1] + "\n", header);
}

TEST_F(PerfMonitor, TheLastMinuteShowsItsFreezesUntilAQuietOneFollows)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    run_pulse(PerfStep::MOBS, 7200 * MS);
    testing::internal::CaptureStderr();
    perf_note_wake(fake_time(fake_steady_us - 2 * SECOND));
    testing::internal::GetCapturedStderr();
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);

    Viewer viewer;
    type_perf(viewer.character);
    EXPECT_NE(viewer.screen().find("  Freezes       1 hang, longest 7200ms; 1 late wake-up, worst 2000ms\n\r"),
        std::string::npos)
        << viewer.screen();

    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer later;
    type_perf(later.character);
    EXPECT_EQ(later.screen().find("Freezes"), std::string::npos) << later.screen();
}

TEST_F(PerfMonitor, PerfNamesWhatTheWorstPulseRanNotALaterOne)
{
    const int numbers[] = { number_of_command("look"), number_of_command("who"), number_of_command("score") };
    const int64_t durations[] = { 10 * MS, 150 * MS, 120 * MS };
    for (int i = 0; i < 3; ++i) {
        run_command_pulse(durations[i], { numbers[i] });
    }
    run_pulse(PerfStep::MOBS, 7200 * MS); // A hang is not a slow pulse, so it is not the worst one.

    Viewer viewer;
    type_perf(viewer.character);
    EXPECT_NE(viewer.screen().find(", commands 150ms (who took 150ms)\n\r"), std::string::npos) << viewer.screen();
}

TEST_F(PerfMonitor, TheWorstPulseShowsThatAZoneOnlyWaitedForTheLog)
{
    slow_pulse_with(PerfStep::ZONES, [] {
        const PerfActionScope reset = PerfActionScope::for_zone(132);
        fake_steady_us += 4 * MS;
        const PerfLogWriteScope write;
        fake_steady_us += 2590 * MS;
    });

    Viewer viewer;
    type_perf(viewer.character);
    EXPECT_NE(viewer.screen().find(", zones 2594ms (zone #132 took 2594ms),\n\r"
                                   "                log writes 2590ms\n\r"),
        std::string::npos)
        << viewer.screen();
}

TEST_F(PerfMonitor, ALastMinuteWithNothingToAverageShowsNoAverage)
{
    run_pulse(PerfStep::COMBAT, 400 * MS);
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 7200 * MS);
    Viewer only_slow;
    type_perf(only_slow.character);
    EXPECT_NE(only_slow.screen().find("  Pulses        - average, 400ms worst\n\r"), std::string::npos)
        << only_slow.screen();

    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer only_a_hang;
    type_perf(only_a_hang.character);
    EXPECT_NE(only_a_hang.screen().find("  Pulses        - average, - worst\n\r"), std::string::npos)
        << only_a_hang.screen();
}

TEST_F(PerfMonitor, TheLastMinuteShowsItsOwnLogWrites)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    {
        const PerfLogWriteScope write;
        fake_steady_us += 30 * MS + 300;
    }
    {
        const PerfLogWriteScope write;
        fake_steady_us += 100;
    }
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer viewer;
    type_perf(viewer.character);
    EXPECT_NE(viewer.screen().find("  Log writes    30ms in all, longest 30ms\n\r"), std::string::npos)
        << viewer.screen();

    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer later;
    type_perf(later.character);
    EXPECT_NE(later.screen().find("  Log writes    0.0ms in all, longest 0.0ms\n\r"), std::string::npos)
        << later.screen();
}

namespace {
// What one hour of the simulation really held, kept without any of the timer's code.
struct HourTally {
    int pulses = 0;
    int slow = 0;
    int behind = 0;
    int hangs = 0;
    int late = 0;
    int64_t longest_hang_us = 0;
    int64_t worst_us = 0;
    int64_t late_worst_us = 0;
    int64_t quick_total_us = 0;
    int64_t slow_total_us = 0;
    int64_t log_total_us = 0;
    int64_t log_worst_us = 0;
    std::vector<int64_t> lengths_us;
    int64_t step_total_us[PERF_STEP_COUNT] = {};
    int64_t step_worst_us[PERF_STEP_COUNT] = {};
    int step_runs[PERF_STEP_COUNT] = {};
};

const char* const COLUMN_STEPS[PERF_STEP_COUNT] = { "connections", "input", "delayed", "commands", "output",
    "prompts", "zones", "mobs", "combat", "hourly", "fast", "msdp", "autosave", "other" };

std::string three_decimals(int64_t duration_us)
{
    char text[32];
    snprintf(text, sizeof(text), "%.3f", duration_us / 1000.0);
    return text;
}

// Each hour's players and round trip, neither always rising nor always falling.
constexpr int SIMULATED_PLAYERS[] = { 3, 1, 4, 2 };
constexpr int SIMULATED_ROUND_TRIP_MS[] = { 80, 45, 90, 30 };
int simulated_hour = 0;
uint32_t simulated_resent = 0;
// When set, the disk may hold up the timer's own work once a minute. It gives the time that took.
std::function<int64_t()> simulated_own_stall;
int64_t simulated_own_stall_us = 0;

bool read_simulated_quality(SocketType, rots_net::ConnectionQuality* out_quality)
{
    *out_quality = rots_net::ConnectionQuality();
    out_quality->round_trip_us = SIMULATED_ROUND_TRIP_MS[simulated_hour] * 1000;
    out_quality->total_resent = simulated_resent;
    if (simulated_own_stall) {
        simulated_own_stall_us += simulated_own_stall();
    }
    return true;
}
} // namespace

// Runs hours of game with pauses of every kind at random, and checks every figure in every row
// against a tally kept beside it: all that starts must end, and be recorded once, in its own hour.
TEST_F(PerfMonitor, HoursOfRandomPausesAreAllRecordedOnceInTheirOwnHour)
{
    constexpr int HOURS = 4;
    constexpr int64_t PULSE_US = 250 * MS;
    for (const unsigned seed : { 1u, 2u, 3u }) {
        SCOPED_TRACE(testing::Message() << "seed " << seed);
        perf_reset_for_tests();
        remove(history_path.c_str());
        remove(log_path.c_str());
        perf_set_quality_reader_for_tests(read_simulated_quality);
        std::mt19937 random(seed);
        const auto chance = [&random](int one_in) { return random() % one_in == 0; };
        const auto between = [&random](int64_t least, int64_t most) {
            return least + static_cast<int64_t>(random() % static_cast<uint32_t>(most - least + 1));
        };

        std::vector<HourTally> hours(HOURS);
        std::multiset<std::string> slow_lines;
        std::multiset<std::string> late_lines;
        std::multiset<std::string> hang_lines;
        int64_t worst_pulse_us = 0;
        std::string worst_cause;

        // They all connect when the hour starts and stay for the whole of it.
        std::vector<std::unique_ptr<descriptor_data>> players;
        const int look = number_of_command("look");
        const int64_t start_us = fake_steady_us;
        int64_t disk_us = 0;
        int64_t host_ticks = 0;
        // Everything a wall clock and the server's counters show follows the one clock.
        int64_t server_written_us = -60 * SECOND;
        const auto set_other_clocks = [&](bool write_now) {
            const int64_t passed_us = fake_steady_us - start_us;
            fake_wall = FIVE_IN_THE_MORNING + static_cast<time_t>(passed_us / SECOND);
            fake_cpu_us = passed_us / 50; // 2% of one processor
            if (!write_now && fake_steady_us - server_written_us < 5 * SECOND) {
                return;
            }
            server_written_us = fake_steady_us;
            const int64_t ticks = passed_us / 10000;
            write_server(ticks * 3 / 10, ticks - ticks * 3 / 10, host_ticks, disk_us);
        };

        simulated_own_stall = [&]() -> int64_t {
            if (!chance(30)) {
                return 0;
            }
            const int64_t stall_us = between(20 * MS, 1500 * MS);
            fake_steady_us += stall_us;
            disk_us += stall_us / MS * MS;
            set_other_clocks(true);
            return stall_us;
        };

        testing::internal::CaptureStderr();
        int hour_now = -1;
        int64_t due_us = fake_steady_us;
        while (true) {
            if (fake_steady_us < due_us) {
                fake_steady_us = due_us;
            }
            int64_t late_us = 0;
            if (chance(2000)) {
                // Now and then one of minutes.
                late_us = chance(8) ? between(60 * SECOND, 400 * SECOND) : between(100 * MS, 4000 * MS);
                fake_steady_us += late_us;
            } else if (chance(500)) {
                fake_steady_us += between(0, 99 * MS); // Not late enough to count.
            }
            set_other_clocks(late_us > 0);
            const int hour = static_cast<int>((fake_wall - FIVE_IN_THE_MORNING) / 3600);
            // A late start belongs to the hour in which the pulse was due.
            if (late_us > 0) {
                HourTally& due_hour = hours[hour_now < 0 ? 0 : hour_now];
                ++due_hour.late;
                due_hour.late_worst_us = std::max(due_hour.late_worst_us, late_us);
                late_lines.insert("PERF: woke " + std::to_string(late_us / MS) + "ms late");
            }
            perf_note_wake(fake_time(due_us));
            if (hour >= HOURS) {
                break;
            }
            if (hour != hour_now) {
                hour_now = hour;
                simulated_hour = hour;
                descriptor_list = nullptr;
                players.clear();
                for (int player = 0; player < SIMULATED_PLAYERS[hour]; ++player) {
                    players.push_back(std::make_unique<descriptor_data>());
                    players.back()->descriptor = 5;
                    players.back()->connected = CON_PLYNG;
                    players.back()->next = descriptor_list;
                    descriptor_list = players.back().get();
                }
            }
            HourTally& tally = hours[hour];

            // One pulse: its steps in the game's order, some with an action, at times a long one.
            const int64_t pulse_start_us = fake_steady_us;
            const int slow_step = chance(400) ? static_cast<int>(random() % (PERF_STEP_COUNT - 1)) : -1;
            const int64_t slow_us = chance(12) ? between(5000 * MS, 9000 * MS) : between(90 * MS, 700 * MS);
            int64_t step_us[PERF_STEP_COUNT] = {};
            bool step_ran[PERF_STEP_COUNT] = {};
            int64_t log_us = 0;
            std::string cause;
            simulated_own_stall_us = 0;
            perf_begin_pulse();
            step_ran[static_cast<int>(PerfStep::OTHER)] = true;
            step_us[static_cast<int>(PerfStep::OTHER)] = simulated_own_stall_us;
            for (int step = 0; step < PERF_STEP_COUNT - 1; ++step) {
                const PerfStep one = static_cast<PerfStep>(step);
                if (one > PerfStep::PROMPTS && step != slow_step && !chance(4)) {
                    continue; // The heartbeat's updates are not due every pulse.
                }
                perf_enter_step(one);
                int64_t took_us = between(0, 900);
                if (step == slow_step) {
                    took_us = slow_us;
                }
                const int64_t before_us = fake_steady_us;
                if (one == PerfStep::COMMANDS) {
                    perf_begin_command();
                    {
                        const PerfCommandScope typed(look);
                        fake_steady_us += took_us;
                    }
                    perf_end_command();
                } else if (one == PerfStep::ZONES) {
                    const PerfActionScope reset = PerfActionScope::for_zone(77);
                    fake_steady_us += took_us;
                } else if (one == PerfStep::MOBS) {
                    const PerfActionScope turn = PerfActionScope::for_mob(1104);
                    const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1107);
                    fake_steady_us += took_us;
                } else {
                    fake_steady_us += took_us;
                }
                if (chance(300)) {
                    const int64_t write_us = chance(20) ? between(100 * MS, 900 * MS) : between(1, 2 * MS);
                    {
                        const PerfLogWriteScope write;
                        fake_steady_us += write_us;
                    }
                    log_us += write_us;
                    tally.log_total_us += write_us;
                    tally.log_worst_us = std::max(tally.log_worst_us, write_us);
                }
                perf_end_step(one);
                step_us[step] = fake_steady_us - before_us;
                step_ran[step] = true;
            }
            const int64_t total_us = fake_steady_us - pulse_start_us;
            set_other_clocks(false);
            perf_end_pulse();

            const int slowest = static_cast<int>(std::max_element(step_us, step_us + PERF_STEP_COUNT) - step_us);
            const std::string step_ms = std::to_string(step_us[slowest] / MS) + "ms";
            cause = std::string(COLUMN_STEPS[slowest]) + " " + step_ms;
            if (total_us >= 5000 * MS) {
                ++tally.hangs;
                tally.longest_hang_us = std::max(tally.longest_hang_us, total_us);
                hang_lines.insert("PERF: game was stuck for " + std::to_string(total_us / MS) + "ms, then carried on (cpu "
                    + std::to_string(total_us / 50 / MS) + "ms): " + cause);
            } else {
                ++tally.pulses;
                tally.lengths_us.push_back(total_us);
                tally.worst_us = std::max(tally.worst_us, total_us);
                tally.behind += total_us > 250 * MS ? 1 : 0;
                if (total_us > worst_pulse_us) {
                    worst_pulse_us = total_us;
                    worst_cause = cause;
                }
                const bool is_slow = total_us >= 100 * MS;
                if (is_slow) {
                    ++tally.slow;
                    tally.slow_total_us += total_us;
                    slow_lines.insert("PERF: slow pulse " + std::to_string(total_us / MS) + "ms");
                } else {
                    tally.quick_total_us += total_us;
                }
                for (int step = 0; step < PERF_STEP_COUNT; ++step) {
                    if (step_ran[step]) {
                        tally.step_worst_us[step] = std::max(tally.step_worst_us[step], step_us[step]);
                        if (!is_slow) {
                            ++tally.step_runs[step];
                            tally.step_total_us[step] += step_us[step];
                        }
                    }
                }
            }

            // The host and the disk hold the server up now and then, at any time.
            if (chance(100)) {
                host_ticks += between(1, 30);
                disk_us += between(1, 50) * MS;
            }
            due_us = std::max(due_us + PULSE_US, fake_steady_us);
        }
        set_other_clocks(true);
        perf_finish();
        simulated_own_stall = nullptr;
        descriptor_list = nullptr;
        const std::string logged = testing::internal::GetCapturedStderr();

        ASSERT_EQ(history_lines().size(), static_cast<size_t>(HOURS) + 1);
        int64_t host_total_ms = 0;
        int64_t disk_total_ms = 0;
        for (int hour = 0; hour < HOURS; ++hour) {
            SCOPED_TRACE(testing::Message() << "hour " << hour);
            const HourTally& tally = hours[hour];
            const size_t row = hour + 1;
            const time_t row_time = FIVE_IN_THE_MORNING + hour * 3600;
            EXPECT_GT(tally.slow, 0);
            EXPECT_GT(tally.hangs, 0);
            EXPECT_GT(tally.late, 0);

            EXPECT_EQ(column("time", row), local_text(row_time).substr(0, 16));
            EXPECT_EQ(column("minutes", row), std::to_string((tally.pulses + 120) / 240));
            EXPECT_EQ(column("pulses", row), std::to_string(tally.pulses));
            EXPECT_EQ(column("slow", row), std::to_string(tally.slow));
            EXPECT_EQ(column("behind", row), std::to_string(tally.behind));
            EXPECT_EQ(column("hangs", row), std::to_string(tally.hangs));
            EXPECT_EQ(column("late", row), std::to_string(tally.late));
            EXPECT_EQ(column("avg_ms", row), three_decimals(tally.quick_total_us / (tally.pulses - tally.slow)));
            EXPECT_EQ(column("worst_ms", row), three_decimals(tally.worst_us));
            EXPECT_EQ(column("longest_hang_ms", row), three_decimals(tally.longest_hang_us));
            EXPECT_EQ(column("late_worst_ms", row), three_decimals(tally.late_worst_us));
            EXPECT_EQ(column("slow_total_ms", row), three_decimals(tally.slow_total_us));
            EXPECT_EQ(column("log_write_ms", row), three_decimals(tally.log_total_us));
            EXPECT_EQ(column("log_write_worst_ms", row), three_decimals(tally.log_worst_us));
            // The 99% figure is a limit: 99 of 100 pulses were no longer, to its step of 0.1 or 1 ms.
            std::vector<int64_t> lengths_us = tally.lengths_us;
            std::sort(lengths_us.begin(), lengths_us.end());
            const double exact_ms = lengths_us[(lengths_us.size() * 99 + 99) / 100 - 1] / 1000.0;
            EXPECT_GE(std::stod(column("p99_ms", row)), exact_ms - 0.001);
            EXPECT_LE(std::stod(column("p99_ms", row)), exact_ms + (exact_ms < 10 ? 0.101 : 1.001));
            for (int step = 0; step < PERF_STEP_COUNT; ++step) {
                const std::string name = COLUMN_STEPS[step];
                SCOPED_TRACE(name);
                EXPECT_EQ(column(name + "_runs", row), std::to_string(tally.step_runs[step]));
                EXPECT_EQ(column(name + "_worst_ms", row), three_decimals(tally.step_worst_us[step]));
                EXPECT_EQ(column(name + "_avg_ms", row),
                    three_decimals(tally.step_total_us[step] / std::max(tally.step_runs[step], 1)));
            }

            EXPECT_EQ(column("players_avg", row), std::to_string(SIMULATED_PLAYERS[hour]) + ".0");
            EXPECT_EQ(column("players_most", row), std::to_string(SIMULATED_PLAYERS[hour]));
            EXPECT_EQ(column("net_typical_ms", row), std::to_string(SIMULATED_ROUND_TRIP_MS[hour]));
            EXPECT_EQ(column("net_worst_ms", row), std::to_string(SIMULATED_ROUND_TRIP_MS[hour]));
            EXPECT_NEAR(std::stod(column("server_cpu_avg", row)), 30.0, 0.3);
            EXPECT_NEAR(std::stod(column("game_cpu_avg", row)), 2.0, 0.05);
            host_total_ms += std::stoll(column("host_took_ms", row));
            disk_total_ms += std::stoll(column("disk_wait_least_ms", row));
        }
        // What the server lost is shared out between the hours, with none of it dropped or doubled.
        EXPECT_EQ(host_total_ms, host_ticks * 10);
        EXPECT_EQ(disk_total_ms, disk_us / MS);

        // Every line tells of a pause that happened, and with those it says it left out there are as
        // many as there were, but for any after the last line of their kind.
        int slow_told = 0;
        int late_told = 0;
        size_t hangs_told = 0;
        int slow_happened = static_cast<int>(slow_lines.size());
        int late_happened = static_cast<int>(late_lines.size());
        std::istringstream text(logged);
        std::string line;
        while (std::getline(text, line)) {
            const size_t at = line.find("PERF: ");
            ASSERT_NE(at, std::string::npos) << line;
            const std::string words = line.substr(at);
            const size_t more = std::min(words.find(" more slow pulses"), words.find(" more late wake-ups"));
            const int left_out = more == std::string::npos ? 0 : atoi(words.c_str() + words.rfind("; ", more) + 2);
            if (words.find("PERF: slow pulse ") == 0) {
                const auto found = slow_lines.find(words.substr(0, words.find(" (")));
                ASSERT_NE(found, slow_lines.end()) << line;
                slow_lines.erase(found);
                slow_told += 1 + left_out;
            } else if (words.find("PERF: woke ") == 0) {
                const auto found = late_lines.find(words.substr(0, words.find(';')));
                ASSERT_NE(found, late_lines.end()) << line;
                late_lines.erase(found);
                late_told += 1 + left_out;
            } else {
                ++hangs_told;
                bool matched = false;
                for (const std::string& hang : hang_lines) {
                    matched = matched || words.find(hang) == 0;
                }
                EXPECT_TRUE(matched) << line;
            }
        }
        EXPECT_EQ(hangs_told, hang_lines.size());
        EXPECT_LE(slow_told, slow_happened);
        EXPECT_GE(slow_told, slow_happened - 3);
        EXPECT_LE(late_told, late_happened);
        EXPECT_GE(late_told, late_happened - 3);
        EXPECT_EQ(lines_of(log_path).size(), static_cast<size_t>(count_lines_with(logged, "PERF: ")));

        Viewer viewer;
        type_perf(viewer.character);
        EXPECT_NE(viewer.screen().find(worst_cause), std::string::npos) << worst_cause << "\n"
                                                                        << viewer.screen();
    }
}

TEST_F(PerfMonitor, PacketsResentInOneHourAreNotInTheNext)
{
    perf_set_quality_reader_for_tests(read_simulated_quality);
    simulated_hour = 0;
    simulated_resent = 10;
    descriptor_data player = {};
    player.descriptor = 5;
    player.connected = CON_PLYNG;
    descriptor_list = &player;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    simulated_resent = 17;
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    fake_wall += 3600;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();
    descriptor_list = nullptr;

    EXPECT_EQ(column("net_resent", 1), "7");
    EXPECT_EQ(column("net_resent", 2), "0");
}

TEST_F(PerfMonitor, APulseWithNoTypedLineDoesNotShowTheLastOnesCommand)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_begin_command();
    {
        const PerfCommandScope typed(number_of_command("look"));
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1107);
        fake_steady_us += 150 * MS;
    }
    perf_end_command();
    perf_end_step(PerfStep::COMMANDS);
    perf_end_pulse();
    fake_steady_us += 20 * SECOND;
    perf_begin_pulse();
    fake_steady_us += 160 * MS;
    perf_end_step(PerfStep::COMMANDS);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("commands 150ms (look took 150ms, script #1107 took 150ms)"), std::string::npos) << logged;
    EXPECT_NE(logged.find("commands 160ms (shaping, text or menu); log writes"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ATypedLineDoesNotShowTheScriptOfTheLineBefore)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_begin_command();
    {
        const PerfCommandScope typed(number_of_command("look"));
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1107);
        fake_steady_us += 20 * MS;
    }
    perf_end_command();
    perf_begin_command();
    {
        const PerfCommandScope typed(number_of_command("who"));
        fake_steady_us += 130 * MS;
    }
    perf_end_command();
    perf_end_step(PerfStep::COMMANDS);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("commands 150ms (who took 130ms); log writes"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ADelayedCommandThatRunsAnotherKeepsItsOwnName)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::DELAYED);
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1104);
        const PerfCommandScope outer(number_of_command("order"));
        fake_steady_us += 10 * MS;
        const PerfCommandScope inner(number_of_command("look"));
        fake_steady_us += 140 * MS;
    }
    perf_end_step(PerfStep::DELAYED);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("(mob #1104 took 150ms, command order took 150ms)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AnHourWithOnlyAHangStillGetsARow)
{
    run_pulse(PerfStep::COMBAT, 7200 * MS);
    perf_finish();

    EXPECT_EQ(column("hangs", 1), "1");
    EXPECT_EQ(column("pulses", 1), "0");
}

TEST_F(PerfMonitor, NothingIsWrittenAfterTheLastRow)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(history_lines().size(), 2u);
}

TEST_F(PerfMonitor, AStartIsLateFromExactlyTheLateMark)
{
    testing::internal::CaptureStderr();
    perf_note_wake(fake_time(fake_steady_us - 100 * MS + 1));
    EXPECT_EQ(perf_since_boot().late(), 0u);
    perf_note_wake(fake_time(fake_steady_us - 100 * MS));
    EXPECT_EQ(perf_since_boot().late(), 1u);
    testing::internal::GetCapturedStderr();
}

// A slow disk still shows in the timer's figures when the log has a thread of its own, but the
// pulse did not wait for it.
TEST_F(PerfMonitor, BackgroundLogWritesCountInTheHourButNotInThePulse)
{
    const std::string logged = slow_pulse_with(PerfStep::ZONES, [] {
        perf_add_background_log_writes(3000 * MS, 2900 * MS);
        fake_steady_us += 150 * MS;
    });
    EXPECT_NE(logged.find("log writes 0ms;"), std::string::npos) << logged;

    perf_finish();
    EXPECT_EQ(column("log_write_ms", 1), "3000.000");
    EXPECT_EQ(column("log_write_worst_ms", 1), "2900.000");
}

// A log whose every write takes a while, on a real clock.
class SlowLog final : public log_writer::LogDestination {
public:
    void write(std::string_view) override { std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    void start_over() override { }
};

TEST_F(PerfMonitor, TheBackgroundLogReportsItsOwnWrites)
{
    static SlowLog server_log;
    static SlowLog last_commands;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    start_background_log(server_log, last_commands);
    // The game asks once a pulse. A stopped log reports nothing more, so ask until the write is done.
    constexpr int MOST_PULSES = 1000;
    write_server_log("one\n");
    for (int pulse = 0; pulse < MOST_PULSES; ++pulse) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        report_background_log();
    }
    EXPECT_TRUE(stop_background_log());
    perf_finish();

    EXPECT_GE(std::stod(column("log_write_worst_ms", 1)), 20.0);
}

TEST_F(PerfMonitor, AWriteTheGameWaitsForIsChargedToThePulse)
{
    // Each reading of the clock moves it, so a timed write takes one step.
    const std::string logged = slow_pulse_with(PerfStep::ZONES, [] {
        fake_steady_step_us = 200 * MS;
        write_server_log("one\n");
        fake_steady_step_us = 0;
    });

    EXPECT_NE(logged.find("log writes 200ms;"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, BackgroundLogWritesAreNotCountedWhileSwitchedOff)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    perf_add_background_log_writes(30 * MS, 30 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
    perf_finish();

    EXPECT_EQ(column("log_write_ms", 1), "0.000");
}

TEST_F(PerfMonitor, LogWritesAreNotTimedWhileSwitchedOff)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    {
        const PerfLogWriteScope write;
        fake_steady_us += 30 * MS;
    }
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
    perf_finish();

    EXPECT_EQ(column("log_write_ms", 1), "0.000");
}

// Whatever part of the heartbeat takes the time, some step must be charged with it.
TEST_F(PerfMonitor, TheHeartbeatLeavesNoTimeOutsideItsSteps)
{
    const std::shared_ptr<GameTickSchedule> schedule = std::make_shared<CombatOnlySchedule>();
    const rots::clocks::SystemClock clock;
    GameHeartbeat heartbeat(schedule, clock);
    fake_steady_step_us = 1000;
    perf_begin_pulse();
    heartbeat.run_pass();
    perf_end_pulse();
    fake_steady_step_us = 0;

    const PerfWindow& window = perf_since_boot();
    int64_t steps_us = 0;
    for (int step = 0; step < PERF_STEP_COUNT; ++step) {
        steps_us += window.step_worst_us(static_cast<PerfStep>(step));
    }
    // The clock moves 1 ms at every reading; the last one ends the pulse.
    EXPECT_EQ(window.worst_us() - steps_us, 1000);
}

namespace {
// Makes the next reading of a connection wait this long for the disk, as when a line about the
// network cannot be written.
std::string stalled_proc_path;
int64_t next_stall_us = 0;

bool read_quality_and_stall(SocketType, rots_net::ConnectionQuality* out_quality)
{
    *out_quality = rots_net::ConnectionQuality();
    out_quality->round_trip_us = 45 * 1000;
    if (next_stall_us > 0) {
        fake_steady_us += next_stall_us;
        std::ofstream(stalled_proc_path + "/pressure/io")
            << "some avg10=0.02 avg60=0.03 avg300=0.00 total=" << next_stall_us << "\n";
        next_stall_us = 0;
    }
    return true;
}
} // namespace

TEST_F(PerfMonitor, ADiskStallInTheTimersOwnMinuteWorkIsInTheSlowLineAndTheHour)
{
    for (const bool hour_changes_too : { false, true }) {
        SCOPED_TRACE(hour_changes_too);
        perf_reset_for_tests();
        remove(history_path.c_str());
        write_server(0, 1000, 0, 0);
        stalled_proc_path = proc_path;
        perf_set_quality_reader_for_tests(read_quality_and_stall);
        descriptor_data player = {};
        player.descriptor = 5;
        player.connected = CON_PLYNG;
        descriptor_list = &player;
        run_pulse(PerfStep::COMBAT, 2 * MS);
        fake_steady_us += 60 * SECOND;
        if (hour_changes_too) {
            fake_wall += 3600;
        }
        next_stall_us = 2000 * MS;
        const std::string logged = run_pulse(PerfStep::COMBAT, 2 * MS);
        perf_finish();
        descriptor_list = nullptr;

        EXPECT_NE(logged.find("disk wait 2000ms or more in 2s"), std::string::npos) << logged;
        EXPECT_EQ(column("disk_wait_least_ms", hour_changes_too ? 2 : 1), "2000");
    }
}

TEST_F(PerfMonitor, AFreezeOfAnyLengthIsInTheHour)
{
    write_server(0, 1000, 0, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 20 * 60 * SECOND;
    write_server(0, 1000, 20 * 60 * 100, 7000 * MS);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(column("host_took_ms", 1), "1200000");
    EXPECT_EQ(column("disk_wait_least_ms", 1), "7000");
}

TEST_F(PerfMonitor, WhatTheServerDidWhileSwitchedOffIsNotInTheHour)
{
    write_server(0, 1000, 0, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    fake_steady_us += 30 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    write_server(0, 1000, 500, 900 * MS);
    fake_steady_us += 30 * SECOND;
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    write_server(0, 1000, 507, 950 * MS);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    perf_finish();

    EXPECT_EQ(column("host_took_ms", 1), "70");
    EXPECT_EQ(column("disk_wait_least_ms", 1), "50");
}

TEST_F(PerfMonitor, TheLastMinuteHoldsNothingFromBeforeTheTimerWasSwitchedOff)
{
    run_pulse(PerfStep::COMBAT, 90 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer viewer;
    type_perf(viewer.character);

    EXPECT_NE(viewer.screen().find("  Pulses        2.0ms average, 2.0ms worst\n\r"), std::string::npos)
        << viewer.screen();
}

TEST_F(PerfMonitor, AMobDoesNotShowTheScriptOrCommandOfTheMobBefore)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::MOBS);
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1104);
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1107);
        const PerfCommandScope command(number_of_command("look"));
        fake_steady_us += 20 * MS;
    }
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1105);
        fake_steady_us += 130 * MS;
    }
    perf_end_step(PerfStep::MOBS);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("mobs 150ms (mob #1105 took 130ms); log writes"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, AMobsScriptAndCommandAreShownEvenIfTheMobBeforeRanLongerOnes)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_enter_step(PerfStep::MOBS);
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1104);
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1107);
        const PerfCommandScope command(number_of_command("look"));
        fake_steady_us += 20 * MS;
    }
    {
        const PerfActionScope turn = PerfActionScope::for_mob(1105);
        fake_steady_us += 120 * MS;
        const PerfTimedScriptScope script(PerfScriptKind::SCRIPT, 1108);
        const PerfCommandScope command(number_of_command("who"));
        fake_steady_us += 10 * MS;
    }
    perf_end_step(PerfStep::MOBS);
    perf_end_pulse();
    const std::string logged = testing::internal::GetCapturedStderr();

    EXPECT_NE(logged.find("(mob #1105 took 130ms, script #1108 took 10ms, command who took 10ms)"), std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, SwitchedOffAndOnTheLastMinuteStartsAfresh)
{
    run_pulse(PerfStep::COMBAT, 2 * MS);
    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    {
        const PerfLogWriteScope write;
        fake_steady_us += 30 * MS;
    }
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 0);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    game_boot_options.set_running_for_tests(OptionId::PERF_TIMER, 1);
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer at_once;
    type_perf(at_once.character);
    EXPECT_NE(at_once.screen().find("The first minute is not over yet."), std::string::npos) << at_once.screen();

    fake_steady_us += 60 * SECOND;
    run_pulse(PerfStep::COMBAT, 2 * MS);
    Viewer later;
    type_perf(later.character);
    EXPECT_NE(later.screen().find("  Log writes    0.0ms in all, longest 0.0ms\n\r"), std::string::npos)
        << later.screen();
}
