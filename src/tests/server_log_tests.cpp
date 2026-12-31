#include "../comm.h"
#include "../program_end.h"
#include "../server_log.h"
#include "../structs.h"
#include "../utils.h"

#include "rots/log_writer/log_writer.h"
#include "rots/log_writer/standard_error_log.h"
#include "scripted_socket.h"

#include <gtest/gtest.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <regex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

int process_input(struct descriptor_data* descriptor);
void flush_queues(struct descriptor_data* descriptor);
void diesig(int signal_number);
extern int iCommands;

namespace {

using socket_test_support::ScriptedSocket;

// How a line's time reads, such as "Thu Dec 24 14:19:06".
const std::string TIME_PATTERN = "[A-Z][a-z]{2} [A-Z][a-z]{2} [ 0-9][0-9] [0-9]{2}:[0-9]{2}:[0-9]{2}";

// How many typed lines last_cmds holds before it starts over.
constexpr int LINES_BEFORE_STARTING_OVER = 200;

// Runs in a folder of its own, with last_cmds open there as prepare_server_process() leaves it.
class ServerLogTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::error_code error;
        previous_folder = std::filesystem::current_path(error);
        ASSERT_FALSE(error) << error.message();
        const std::string test_name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
        const std::string run_name = std::to_string(std::random_device { }());
        folder = std::filesystem::temp_directory_path(error) / ("rots_server_log_" + test_name + "_" + run_name);
        ASSERT_TRUE(std::filesystem::create_directories(folder, error)) << error.message();
        std::filesystem::current_path(folder, error);
        ASSERT_FALSE(error) << error.message();

        open_last_commands();
        previous_command_count = iCommands;
        iCommands = 0;
    }

    void TearDown() override
    {
        EXPECT_TRUE(stop_background_log());
        iCommands = previous_command_count;
        std::error_code ignored;
        std::filesystem::current_path(previous_folder, ignored);
        std::filesystem::remove_all(folder, ignored);
    }

    // What a file in the test's folder holds now.
    [[nodiscard]] static std::string text_of(const char* file_name)
    {
        std::ifstream file(file_name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] static std::string last_commands() { return text_of("last_cmds"); }

private:
    std::filesystem::path previous_folder;
    std::filesystem::path folder;
    int previous_command_count = 0;
};

// A player in the game whose typed lines the test supplies.
class TypingPlayer {
public:
    explicit TypingPlayer(const char* name)
        : player_name(name)
    {
        character.player.name = player_name.data();
        character.desc = &descriptor;
        descriptor.character = &character;
        descriptor.connected = CON_PLYNG;
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        descriptor.descriptor = socket.handle();
    }

    ~TypingPlayer() { flush_queues(&descriptor); }

    TypingPlayer(const TypingPlayer&) = delete;
    TypingPlayer& operator=(const TypingPlayer&) = delete;

    void type(const std::string& line)
    {
        socket.queue_input(line + "\n");
        process_input(&descriptor);
    }

    // The line last_cmds gets for something this player typed.
    [[nodiscard]] std::string logged(const std::string& line) const
    {
        std::array<char, 1024> expected { };
        std::snprintf(expected.data(), expected.size(), "%3d %-16s: %s\n", static_cast<int>(socket.handle()),
            player_name.c_str(), line.c_str());
        return expected.data();
    }

    descriptor_data descriptor {};

private:
    ScriptedSocket socket;
    std::string player_name;
    char_data character {};
};

// The last line a program logs before it ends.
constexpr const char* LAST_LINE = "the last line";
// How long a slow disk takes: well over the time a program needs to end without waiting.
constexpr std::chrono::seconds SLOW_WRITE(2);
// A time limit no slow write reaches.
constexpr std::chrono::milliseconds SHORT_LIMIT(200);
// What the restart script reads as a reboot.
constexpr int REBOOT_STATUS = 52;
// What a test's program ends with when it ends through exit() and so runs its exit handlers.
constexpr int CLEANED_UP_STATUS = 77;
// What a test's program ends with when nothing ended it while it hung.
constexpr int HUNG_STATUS = 78;

// Standard error on a disk that takes delay for each write.
class SlowErrorLog final : public log_writer::LogDestination {
public:
    explicit SlowErrorLog(std::chrono::seconds write_delay)
        : delay(write_delay)
    {
    }

    void write(std::string_view text) override
    {
        std::this_thread::sleep_for(delay);
        standard_error.write(text);
    }

    void start_over() override { }

private:
    std::chrono::seconds delay;
    log_writer::StandardErrorLog standard_error;
};

// A log nobody reads.
class NoLog final : public log_writer::LogDestination {
public:
    void write(std::string_view) override { }
    void start_over() override { }
};

// Starts the background log on a disk that takes delay for each write, and gives it LAST_LINE. For
// a program about to end.
void log_a_last_line(std::chrono::seconds delay)
{
    // They outlive the writer, which the end of the program may leave running.
    static SlowErrorLog slow_log(delay);
    static NoLog no_log;
    if (prepare_for_background_threads()) {
        start_background_log(slow_log, no_log);
    }
    log(LAST_LINE);
}

// A log in memory that holds every write back until it is released.
class HeldLog final : public log_writer::LogDestination {
public:
    void write(std::string_view text) override
    {
        std::unique_lock<std::mutex> lock(guard);
        ++writes_started;
        changed.notify_all();
        changed.wait(lock, [this]() -> bool { return released; });
        contents.append(text);
    }

    void start_over() override { }

    void release()
    {
        {
            const std::scoped_lock lock(guard);
            released = true;
        }
        changed.notify_all();
    }

    void wait_for_a_write()
    {
        std::unique_lock<std::mutex> lock(guard);
        changed.wait(lock, [this]() -> bool { return writes_started > 0; });
    }

    [[nodiscard]] std::string text()
    {
        const std::scoped_lock lock(guard);
        return contents;
    }

private:
    // Guards every member below.
    std::mutex guard;
    std::condition_variable changed;
    bool released = false;
    int writes_started = 0;
    std::string contents;
};

// A LogWriteTimer that records how many synchronous writes it wrapped and invokes the callback.
class RecordingLogWriteTimer final : public LogWriteTimer {
public:
    void time_write(void (*write_function)(void*), void* context) override
    {
        ASSERT_NE(write_function, nullptr);
        ++timed_writes;
        write_function(context);
    }

    void add_background_writes(
        std::chrono::microseconds, std::chrono::microseconds) override
    {
    }

    [[nodiscard]] int timed_write_count() const
    {
        return timed_writes;
    }

private:
    // Number of synchronous write calls observed by time_write().
    int timed_writes = 0;
};

} // namespace

TEST_F(ServerLogTest, LogWritesTheTimeAndTheText)
{
    testing::internal::CaptureStderr();
    log("Entering game loop.");
    const std::string written = testing::internal::GetCapturedStderr();

    EXPECT_TRUE(std::regex_match(written, std::regex(TIME_PATTERN + " :: Entering game loop\\.\n"))) << written;
}

TEST_F(ServerLogTest, LogKeepsALongLineWhole)
{
    const std::string long_text(20000, 'x');
    testing::internal::CaptureStderr();
    log(long_text.c_str());
    const std::string written = testing::internal::GetCapturedStderr();

    EXPECT_NE(written.find(" :: " + long_text + "\n"), std::string::npos) << written.size();
}

TEST_F(ServerLogTest, LogSurvivesAMissingText)
{
    testing::internal::CaptureStderr();
    log(nullptr);
    const std::string written = testing::internal::GetCapturedStderr();

    EXPECT_NE(written.find(" :: (null)\n"), std::string::npos) << written;
}

TEST_F(ServerLogTest, MudlogWritesItsTypeFirst)
{
    testing::internal::CaptureStderr();
    mudlog("Socket 7 connected.", NRM, -1, TRUE);
    const std::string written = testing::internal::GetCapturedStderr();

    const std::regex expected(std::to_string(NRM) + ", " + TIME_PATTERN + " :: Socket 7 connected\\.\n");
    EXPECT_TRUE(std::regex_match(written, expected)) << written;
}

TEST_F(ServerLogTest, MudlogWritesNothingWhenItIsNotForTheFile)
{
    testing::internal::CaptureStderr();
    mudlog("only for immortals", NRM, -1, FALSE);

    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
}

TEST_F(ServerLogTest, LastCommandsHoldsWhatAPlayerTypes)
{
    TypingPlayer player("Beren");
    player.type("look");
    player.type("north");

    EXPECT_EQ(last_commands(), player.logged("look") + player.logged("north"));
}

TEST_F(ServerLogTest, LastCommandsLeavesOutLinesTypedOutsideTheGame)
{
    TypingPlayer player("Beren");
    player.descriptor.connected = CON_ACCTMENU;
    player.type("Secret1");

    EXPECT_EQ(last_commands(), "");
}

TEST_F(ServerLogTest, LastCommandsStartsOverAfterTwoHundredLines)
{
    TypingPlayer player("Beren");
    std::string expected;
    for (int line_number = 0; line_number < LINES_BEFORE_STARTING_OVER; ++line_number) {
        const std::string line = "say " + std::to_string(line_number);
        player.type(line);
        expected += player.logged(line);
    }
    EXPECT_EQ(last_commands(), expected);

    player.type("quit");
    EXPECT_EQ(last_commands(), player.logged("quit"));
}

TEST_F(ServerLogTest, LastCommandsKeepsALongNameAndALongLineWhole)
{
    // A switched immortal plays under the mob's description, which can be longer than any name.
    const std::string description = "a very old and weather-beaten statue of a forgotten king of Arnor";
    const std::string longest_line(MAX_INPUT_LENGTH - 3, 'x');
    TypingPlayer player(description.c_str());
    player.type(longest_line);
    player.type("look");

    EXPECT_EQ(last_commands(), player.logged(longest_line) + player.logged("look"));
}

TEST_F(ServerLogTest, ErrorsReadAsPerrorWritesThem)
{
    testing::internal::CaptureStderr();
    errno = ENOENT;
    perror("Accept");
    const std::string expected = testing::internal::GetCapturedStderr();

    testing::internal::CaptureStderr();
    errno = ENOENT;
    write_error_to_server_log("Accept");
    EXPECT_EQ(testing::internal::GetCapturedStderr(), expected);
}

TEST_F(ServerLogTest, BackgroundLogKeepsTheLinesAndTheirOrder)
{
    testing::internal::CaptureStderr();
    log("before");
    start_background_log();
    log("one");
    mudlog("two", NRM, -1, TRUE);
    log("three");
    EXPECT_TRUE(stop_background_log());
    log("after");
    const std::string written = testing::internal::GetCapturedStderr();

    const std::regex expected(TIME_PATTERN + " :: before\n" + TIME_PATTERN
        + " :: Writing the logs in the background\\.\n" + TIME_PATTERN + " :: one\n" + std::to_string(NRM) + ", "
        + TIME_PATTERN + " :: two\n" + TIME_PATTERN + " :: three\n" + TIME_PATTERN + " :: after\n");
    EXPECT_TRUE(std::regex_match(written, expected)) << written;
}

TEST_F(ServerLogTest, BackgroundLogKeepsLastCommandsAsBefore)
{
    start_background_log();
    TypingPlayer player("Beren");
    for (int line_number = 0; line_number < LINES_BEFORE_STARTING_OVER; ++line_number) {
        player.type("look");
    }
    player.type("north");
    player.type("quit");
    EXPECT_TRUE(stop_background_log());

    EXPECT_EQ(last_commands(), player.logged("north") + player.logged("quit"));
}

TEST_F(ServerLogTest, StartingTheBackgroundLogTwiceAndStoppingItTwiceIsHarmless)
{
    testing::internal::CaptureStderr();
    start_background_log();
    start_background_log();
    log("one");
    EXPECT_TRUE(stop_background_log());
    EXPECT_TRUE(stop_background_log());
    const std::string written = testing::internal::GetCapturedStderr();

    EXPECT_NE(written.find(" :: one\n"), std::string::npos) << written;
    EXPECT_EQ(written.find("in the background"), written.rfind("in the background")) << written;
}

TEST_F(ServerLogTest, OpeningLastCommandsKeepsTheLastRuns)
{
    write_last_command("look\n");
    open_last_commands();

    EXPECT_EQ(text_of("crash_cmds"), "look\n");
    EXPECT_EQ(last_commands(), "");
}

TEST_F(ServerLogTest, StoppingGivesUpOnAStalledDiskAndKeepsTheLinesForLater)
{
    static HeldLog held_log;
    static NoLog no_log;
    start_background_log(held_log, no_log);
    log("one");
    EXPECT_FALSE(stop_background_log(SHORT_LIMIT));
    log("two");

    held_log.release();
    EXPECT_TRUE(stop_background_log());
    EXPECT_NE(held_log.text().find(" :: one\n"), std::string::npos) << held_log.text();
    EXPECT_NE(held_log.text().find(" :: two\n"), std::string::npos) << held_log.text();
}

TEST_F(ServerLogTest, SaysHowManyLinesASlowDiskLost)
{
    static HeldLog held_log;
    static NoLog no_log;
    start_background_log(held_log, no_log);
    write_server_log("held\n");
    held_log.wait_for_a_write();
    write_server_log(std::string(log_writer::MAX_WAITING_BYTES, 'x'));
    write_server_log("lost\n");
    write_server_log("lost\n");
    held_log.release();

    // There is room to say so only once the backlog is taken; the game asks once a pulse.
    const std::string expected = "SYSERR: 2 log lines were lost because the disk was too slow.\n";
    for (int pulse = 0; pulse < 1000 && held_log.text().find(expected) == std::string::npos; ++pulse) {
        report_background_log();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_NE(held_log.text().find(expected), std::string::npos);
}

// The program ends as it does after a shutdown, a reboot or a stop signal.
TEST_F(ServerLogTest, EndingTheProgramWritesTheLastLinesAndKeepsItsStatus)
{
    EXPECT_EXIT(
        {
            log_a_last_line(SLOW_WRITE);
            end_program(REBOOT_STATUS);
        },
        ::testing::ExitedWithCode(REBOOT_STATUS), LAST_LINE);
}

TEST_F(ServerLogTest, EndingTheProgramGivesUpOnAStalledDiskAndKeepsItsStatus)
{
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    EXPECT_EXIT(
        {
            log_a_last_line(std::chrono::seconds(60));
            end_program(REBOOT_STATUS, SHORT_LIMIT);
        },
        ::testing::ExitedWithCode(REBOOT_STATUS), "");
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(30));
}

// An exit that does not go through end_program(), such as the CREATE macro's when memory runs out.
TEST_F(ServerLogTest, ExitingWritesTheLastLines)
{
    EXPECT_EXIT(
        {
            log_a_last_line(SLOW_WRITE);
            std::exit(1);
        },
        ::testing::ExitedWithCode(1), LAST_LINE);
}

// How the program ends is left open: under 32-bit emulation the crash report crashes again.
TEST_F(ServerLogTest, ACrashWritesTheLastLines)
{
    EXPECT_DEATH(
        {
            std::signal(SIGSEGV, sigsegv_handler);
            log_a_last_line(SLOW_WRITE);
            std::raise(SIGSEGV);
        },
        LAST_LINE);
}

// The signals that save the players first, such as SIGFPE, end the program as a normal stop does.
TEST_F(ServerLogTest, ACrashThatSavesThePlayersWritesTheLastLinesAndEndsWithSuccess)
{
    EXPECT_EXIT(
        {
            std::signal(SIGFPE, diesig);
            log_a_last_line(SLOW_WRITE);
            std::raise(SIGFPE);
        },
        ::testing::ExitedWithCode(0), LAST_LINE);
}

TEST_F(ServerLogTest, ACrashThatSavesThePlayersEndsWithSuccessWithoutTheBackgroundLog)
{
    EXPECT_EXIT(
        {
            std::signal(SIGFPE, diesig);
            log(LAST_LINE);
            std::raise(SIGFPE);
        },
        ::testing::ExitedWithCode(0), LAST_LINE);
}

TEST_F(ServerLogTest, AnAbortWritesTheLastLines)
{
    EXPECT_DEATH(
        {
            log_a_last_line(SLOW_WRITE);
            std::abort();
        },
        LAST_LINE);
}

// diesig() takes the lines away from the writer and then saves the players, which can crash too.
// The second handler must still end the program without exit(), whose handlers would run here.
TEST_F(ServerLogTest, ACrashWhileHandlingACrashStillEndsWithoutCleaningUp)
{
    EXPECT_EXIT(
        {
            log_a_last_line(SLOW_WRITE);
            std::atexit([]() { std::_Exit(CLEANED_UP_STATUS); });
            begin_crash(CrashWork::SAVE_PLAYERS);
            begin_crash(CrashWork::REPORT);
            end_crashed_program(0);
        },
        ::testing::ExitedWithCode(0), LAST_LINE);
}

// The restart script waits for the program to end, so a crash report that hangs must not keep it.
// Takes 10 seconds, the time a report gets.
TEST_F(ServerLogTest, ACrashWhoseReportHangsIsEnded)
{
    EXPECT_EXIT(
        {
            log_a_last_line(std::chrono::seconds(0));
            begin_crash(CrashWork::REPORT);
            std::this_thread::sleep_for(std::chrono::seconds(30));
            std::_Exit(HUNG_STATUS);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE), LAST_LINE);
}

// Saving every player can take longer than a report, and ending it early would cut a file short.
TEST_F(ServerLogTest, ACrashThatSavesThePlayersGetsLongerThanAReport)
{
    EXPECT_EXIT(
        {
            log_a_last_line(std::chrono::seconds(0));
            begin_crash(CrashWork::SAVE_PLAYERS);
            std::this_thread::sleep_for(std::chrono::seconds(12));
            end_crashed_program(0);
        },
        ::testing::ExitedWithCode(0), LAST_LINE);
}

// Without a second thread a crash ends through exit(), as it always has.
TEST_F(ServerLogTest, ACrashWithOneThreadCleansUp)
{
    EXPECT_EXIT(
        {
            std::atexit([]() { std::_Exit(CLEANED_UP_STATUS); });
            begin_crash(CrashWork::REPORT);
            end_crashed_program(0);
        },
        ::testing::ExitedWithCode(CLEANED_UP_STATUS), "");
}

TEST_F(ServerLogTest, TimeWriteWrapsSynchronousWrites)
{
    RecordingLogWriteTimer timer;
    set_log_write_timer(&timer);
    testing::internal::CaptureStderr();
    write_server_log("timed line\n");
    const std::string written = testing::internal::GetCapturedStderr();
    set_log_write_timer(nullptr);

    EXPECT_EQ(timer.timed_write_count(), 1);
    EXPECT_EQ(written, "timed line\n");
}

TEST_F(ServerLogTest, FinishInSignalHandlerClearsWriteTimer)
{
    RecordingLogWriteTimer timer;
    set_log_write_timer(&timer);
    finish_background_log_in_signal_handler(SHORT_LIMIT);

    testing::internal::CaptureStderr();
    write_server_log("after signal\n");
    const std::string written = testing::internal::GetCapturedStderr();
    set_log_write_timer(nullptr);

    EXPECT_EQ(timer.timed_write_count(), 0);
    EXPECT_EQ(written, "after signal\n");
}

// ::testing::KilledBySignal is unavailable on Windows.
#ifndef _WIN32
// Tests non-abort() SIGABRT delivery (such as kill -ABRT) so the test confirms handle_abort()
// terminates with SIGABRT instead of returning to _Exit(HUNG_STATUS).
TEST_F(ServerLogTest, AnAbortWithAStalledLogStillTerminates)
{
    constexpr std::chrono::seconds STALLED_WRITE(60);
    constexpr std::chrono::seconds STALL_TIMEOUT(30);
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    EXPECT_EXIT(
        {
            log_a_last_line(STALLED_WRITE);
            std::raise(SIGABRT);
            std::_Exit(HUNG_STATUS);
        },
        ::testing::KilledBySignal(SIGABRT), "");
    const std::chrono::steady_clock::duration elapsed = std::chrono::steady_clock::now() - started;
    const std::chrono::milliseconds elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    EXPECT_LT(elapsed_ms, STALL_TIMEOUT) << "elapsed_ms=" << elapsed_ms.count();
}
#endif

// Verifies stop_log_at_exit() forfeits exit(0)'s status after a crash handler gave up, rather than hanging.
TEST_F(ServerLogTest, ExitingAfterGivingUpOnAStalledLogExitsWithFailure)
{
    constexpr std::chrono::seconds STALLED_WRITE(60);
    constexpr std::chrono::seconds STALL_TIMEOUT(30);
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    EXPECT_EXIT(
        {
            log_a_last_line(STALLED_WRITE);
            finish_background_log_in_signal_handler(SHORT_LIMIT);
            std::exit(0);
        },
        ::testing::ExitedWithCode(EXIT_FAILURE), "");
    const std::chrono::steady_clock::duration elapsed = std::chrono::steady_clock::now() - started;
    const std::chrono::milliseconds elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    EXPECT_LT(elapsed_ms, STALL_TIMEOUT) << "elapsed_ms=" << elapsed_ms.count();
}
