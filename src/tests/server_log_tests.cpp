#include "../comm.h"
#include "../structs.h"
#include "../utils.h"

#include "scripted_socket.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <system_error>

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
        folder = std::filesystem::temp_directory_path(error) / ("rots_server_log_" + test_name);
        std::filesystem::remove_all(folder, error);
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
    {
        character.player.name = player_name.data();
        std::snprintf(player_name.data(), player_name.size(), "%s", name);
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
        char expected[MAX_INPUT_LENGTH] = {};
        std::snprintf(expected, sizeof(expected), "%3d %-16s: %s\n", static_cast<int>(socket.handle()),
            player_name.data(), line.c_str());
        return expected;
    }

    descriptor_data descriptor {};

private:
    ScriptedSocket socket;
    std::array<char, 32> player_name {};
    char_data character {};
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
