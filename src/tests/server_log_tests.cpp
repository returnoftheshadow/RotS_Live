#include "../comm.h"
#include "../game_boot_options.h"
#include "../server_log.h"
#include "../structs.h"
#include "../utils.h"

#include "scripted_socket.h"

#include <gtest/gtest.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <regex>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>

int process_input(struct descriptor_data* descriptor);
void flush_queues(struct descriptor_data* descriptor);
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

        previous_command_file = fpCommand;
        previous_command_count = iCommands;
        fpCommand = std::fopen("last_cmds", "w");
        ASSERT_NE(fpCommand, nullptr);
        iCommands = 0;
    }

    void TearDown() override
    {
        stop_background_log();
        if (fpCommand != nullptr && fpCommand != previous_command_file) {
            std::fclose(fpCommand);
        }
        fpCommand = previous_command_file;
        iCommands = previous_command_count;
        std::error_code ignored;
        std::filesystem::current_path(previous_folder, ignored);
        std::filesystem::remove_all(folder, ignored);
    }

    // What last_cmds holds now.
    [[nodiscard]] static std::string last_commands()
    {
        std::ifstream file("last_cmds", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

private:
    std::filesystem::path previous_folder;
    std::filesystem::path folder;
    FILE* previous_command_file = nullptr;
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
// More than a pipe holds, so that writing it stalls until someone reads.
constexpr std::size_t LONG_LINE_LENGTH = 512 * 1024;
// How long nobody reads the dying program's log: well under the time a crash waits for a slow
// disk, and well over the time it takes to die without waiting.
constexpr std::chrono::seconds STALL(2);

// Runs a program that logs a long line and LAST_LINE in the background and then calls end_program,
// while its log is stalled. Returns what reached the log. It uses POSIX calls: standard C++ can neither end
// a program without ending the test nor stall a stream.
std::string log_of_a_program_that_ends(void (*end_program)())
{
    std::array<int, 2> log_pipe { };
    if (pipe(log_pipe.data()) != 0) {
        return "no pipe";
    }
    const pid_t child = fork();
    if (child == 0) {
        dup2(log_pipe[1], STDERR_FILENO);
        close(log_pipe[0]);
        close(log_pipe[1]);
        start_background_log();
        const std::string long_line(LONG_LINE_LENGTH, 'x');
        log(long_line.c_str());
        // Long enough for the writing to start, so that the last line waits behind it.
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        log(LAST_LINE);
        end_program();
        _exit(0);
    }

    close(log_pipe[1]);
    std::this_thread::sleep_for(STALL);
    std::string written;
    std::array<char, 65536> piece { };
    ssize_t length = 0;
    while ((length = read(log_pipe[0], piece.data(), piece.size())) > 0) {
        written.append(piece.data(), static_cast<std::size_t>(length));
    }
    close(log_pipe[0]);
    waitpid(child, nullptr, 0);
    return written;
}

// True if both lines were written whole.
bool has_every_line(const std::string& written)
{
    const std::size_t long_line_end = written.find(std::string(LONG_LINE_LENGTH, 'x') + "\n");
    return long_line_end != std::string::npos
        && written.find(std::string(" :: ") + LAST_LINE + "\n", long_line_end) != std::string::npos;
}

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

TEST_F(ServerLogTest, BackgroundLogIsOffUnlessItIsTurnedOnAndWaitsForAReboot)
{
    EXPECT_STREQ(BOOT_OPTION_DEFS[BOOT_BACKGROUND_LOG].name, "background_log");
    EXPECT_EQ(boot_options_defaults().v[BOOT_BACKGROUND_LOG], 0);
    EXPECT_TRUE(BOOT_OPTION_DEFS[BOOT_BACKGROUND_LOG].reboot);
}

TEST_F(ServerLogTest, BackgroundLogKeepsTheLinesAndTheirOrder)
{
    testing::internal::CaptureStderr();
    log("before");
    start_background_log();
    log("one");
    mudlog("two", NRM, -1, TRUE);
    log("three");
    stop_background_log();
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
    stop_background_log();

    EXPECT_EQ(last_commands(), player.logged("north") + player.logged("quit"));
}

TEST_F(ServerLogTest, StartingTheBackgroundLogTwiceAndStoppingItTwiceIsHarmless)
{
    testing::internal::CaptureStderr();
    start_background_log();
    start_background_log();
    log("one");
    stop_background_log();
    stop_background_log();
    const std::string written = testing::internal::GetCapturedStderr();

    EXPECT_NE(written.find(" :: one\n"), std::string::npos) << written;
    EXPECT_EQ(written.find("in the background"), written.rfind("in the background")) << written;
}

// Exiting without stopping the log is how the game ends after a shutdown, a reboot or a stop signal.
TEST_F(ServerLogTest, ExitingWritesTheLastLines)
{
    const std::string written = log_of_a_program_that_ends([]() -> void { std::exit(0); });

    EXPECT_TRUE(has_every_line(written)) << written.size() << " bytes written";
}

TEST_F(ServerLogTest, ACrashWritesTheLastLines)
{
    const std::string written = log_of_a_program_that_ends([]() -> void {
        signal(SIGSEGV, sigsegv_handler);
        std::raise(SIGSEGV);
    });

    EXPECT_TRUE(has_every_line(written)) << written.size() << " bytes written";
}

TEST_F(ServerLogTest, AnAbortWritesTheLastLines)
{
    const std::string written = log_of_a_program_that_ends([]() -> void { std::abort(); });

    EXPECT_TRUE(has_every_line(written)) << written.size() << " bytes written";
}
