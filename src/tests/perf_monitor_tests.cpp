#include "../perf_monitor.h"

#include "../game_boot_options.h"
#include "../game_heartbeat.h"
#include "../game_tick_schedule.h"
#include "../interpre.h"
#include "../perf_stats.h"
#include "../structs.h"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <unistd.h>

extern struct descriptor_data* descriptor_list;
extern struct char_data* combat_list;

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
        previous_option = boot_option(BOOT_PERF_TIMER);
        boot_options_set_running_for_tests(BOOT_PERF_TIMER, 1);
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
        boot_options_set_running_for_tests(BOOT_PERF_TIMER, previous_option);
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
        perf_end_step(PerfStep::Commands);
        perf_end_pulse();
        return testing::internal::GetCapturedStderr();
    }

private:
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
    run_pulse(PerfStep::Autosave, 40 * MS);

    const PerfWindow& window = perf_since_boot();
    EXPECT_EQ(window.pulses(), 1u);
    EXPECT_EQ(window.worst_us(), 40 * MS);
    EXPECT_EQ(window.worst_when(), FIVE_IN_THE_MORNING);
    EXPECT_EQ(window.step_worst_us(PerfStep::Autosave), 40 * MS);
    EXPECT_FALSE(window.step_ever_ran(PerfStep::Mobs));
}

TEST_F(PerfMonitor, CallsWithNoOpenPulseDoNothing)
{
    perf_end_step(PerfStep::Mobs);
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
    perf_end_step(PerfStep::Connections);
    fake_steady_us += 5 * MS;
    perf_end_step(PerfStep::Input);
    fake_steady_us += 3 * MS;
    perf_end_step(PerfStep::Connections);
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::Connections), 5 * MS);
    EXPECT_EQ(perf_since_boot().step_worst_us(PerfStep::Input), 5 * MS);
    EXPECT_EQ(perf_since_boot().worst_us(), 10 * MS);
}

TEST_F(PerfMonitor, ABadStepIsIgnored)
{
    perf_begin_pulse();
    fake_steady_us += 2 * MS;
    perf_end_step(PerfStep::Count);
    perf_end_step(static_cast<PerfStep>(-1));
    perf_end_pulse();

    EXPECT_EQ(perf_since_boot().worst_us(), 2 * MS);
}

TEST_F(PerfMonitor, SlowPulseLogsOneLine)
{
    EXPECT_EQ(run_pulse(PerfStep::Mobs, 99 * MS), "");

    const std::string logged = run_pulse(PerfStep::Autosave, 182 * MS);
    EXPECT_EQ(count_lines_with(logged, "PERF:"), 1) << logged;
    EXPECT_NE(logged.find("PERF: slow pulse 182ms (cpu 0ms): autosave 182ms; 0 playing"),
        std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, SlowLinesAreLimitedButStillCounted)
{
    run_pulse(PerfStep::Autosave, 182 * MS);
    EXPECT_EQ(run_pulse(PerfStep::Autosave, 182 * MS), "");
    fake_steady_us += 10 * SECOND;

    const std::string logged = run_pulse(PerfStep::Autosave, 182 * MS);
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
    perf_end_step(PerfStep::Commands);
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
    perf_end_step(PerfStep::Delayed);
    perf_begin_command();
    fake_steady_us += 150 * MS;
    perf_end_command();
    perf_end_step(PerfStep::Commands);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("(shaping, text or menu)"), std::string::npos) << logged;
}

TEST_F(PerfMonitor, ACommandMayFreeItsOwnCharacter)
{
    char_data* typist = static_cast<char_data*>(calloc(1, sizeof(char_data)));
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    perf_begin_command();
    perf_note_command(number_of_command("quit"));
    free(typist);
    fake_steady_us += 150 * MS;
    perf_end_command();
    perf_end_step(PerfStep::Commands);
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_NE(logged.find("(quit)"), std::string::npos) << logged;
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
    boot_options_set_running_for_tests(BOOT_PERF_TIMER, 0);

    EXPECT_EQ(run_pulse(PerfStep::Autosave, 182 * MS), "");
    EXPECT_EQ(perf_since_boot().pulses(), 0u);
}

TEST_F(PerfMonitor, SwitchedOffMidPulseThatPulseFinishes)
{
    perf_begin_pulse();
    fake_steady_us += 5 * MS;
    boot_options_set_running_for_tests(BOOT_PERF_TIMER, 0);
    perf_end_step(PerfStep::Mobs);
    perf_end_pulse();
    run_pulse(PerfStep::Mobs, 5 * MS);

    EXPECT_EQ(perf_since_boot().pulses(), 1u);
}

TEST_F(PerfMonitor, AHangIsLoggedAndLeftOutOfTheNumbers)
{
    run_pulse(PerfStep::Mobs, 3 * MS);
    // The slow line limit does not hide a hang.
    run_pulse(PerfStep::Autosave, 182 * MS);

    const std::string logged = run_pulse(PerfStep::Mobs, 7200 * MS);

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
    perf_end_step(PerfStep::Delayed);
    perf_begin_command();
    perf_note_command(number_of_command("force"));
    {
        PerfScriptScope script(PerfScriptKind::Script, 2709);
        script.at_line(12);
        perf_stuck_alarm(SIGALRM);
        perf_stuck_alarm(SIGALRM);
    }
    perf_end_command();
    perf_end_pulse();

    const std::string logged = testing::internal::GetCapturedStderr();
    EXPECT_EQ(count_lines_with(logged, "game is stuck"), 1) << logged;
    EXPECT_NE(logged.find("command force, script #2709 line 12, last step finished: delayed"),
        std::string::npos)
        << logged;
}

TEST_F(PerfMonitor, ANestedScriptGivesTheOuterOnesPlaceBack)
{
    testing::internal::CaptureStderr();
    perf_begin_pulse();
    PerfScriptScope outer(PerfScriptKind::Script, 100);
    outer.at_line(3);
    {
        PerfScriptScope inner(PerfScriptKind::MobProgram, 1540);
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

    run_pulse(PerfStep::Mobs, 1 * MS);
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

    boot_options_set_running_for_tests(BOOT_PERF_TIMER, 0);
    perf_begin_pulse();
    EXPECT_EQ(alarm(0), 0u);
}

TEST_F(PerfMonitor, TheSwitchIsOnUnlessChangedAndNeedsNoReboot)
{
    EXPECT_STREQ(BOOT_OPTION_DEFS[BOOT_PERF_TIMER].name, "perf_timer");
    EXPECT_EQ(boot_options_defaults().v[BOOT_PERF_TIMER], 1);
    EXPECT_FALSE(BOOT_OPTION_DEFS[BOOT_PERF_TIMER].reboot);
}

TEST_F(PerfMonitor, TheHeartbeatChargesOnlyTheUpdatesThatRan)
{
    const std::shared_ptr<GameTickSchedule> schedule = std::make_shared<CombatOnlySchedule>();
    GameHeartbeat heartbeat(schedule);

    perf_begin_pulse();
    heartbeat.run_pass();
    perf_end_pulse();

    const PerfWindow& window = perf_since_boot();
    EXPECT_TRUE(window.step_ever_ran(PerfStep::Combat));
    EXPECT_TRUE(window.step_ever_ran(PerfStep::Msdp));
    EXPECT_TRUE(window.step_ever_ran(PerfStep::Other));
    for (const PerfStep step : { PerfStep::Zones, PerfStep::Mobs, PerfStep::Hourly, PerfStep::Fast, PerfStep::Autosave }) {
        EXPECT_FALSE(window.step_ever_ran(step)) << static_cast<int>(step);
    }
}

TEST_F(PerfMonitor, TheRealClockNeverGoesBack)
{
    perf_set_clock_for_tests(nullptr);
    for (int i = 0; i < 1000; ++i) {
        perf_begin_pulse();
        perf_end_step(PerfStep::Other);
        perf_end_pulse();
    }

    EXPECT_EQ(perf_since_boot().pulses(), 1000u);
    EXPECT_LT(perf_since_boot().average_us(), 5 * MS);
}
