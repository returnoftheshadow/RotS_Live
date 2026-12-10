// Who may use a command, checked by typing it as a player does: command_interpreter refuses a
// command whose row in the command table is above the speaker's level.
#include "scripted_room_fixture.h"

#include <cstring>
#include <string>
#include <string_view>

extern int circle_shutdown;
extern int circle_reboot;
void assign_command_pointers(void);

using namespace scripted_room;

namespace {

// What command_interpreter (interpre.cpp) answers a command above the speaker's level.
constexpr std::string_view UNRECOGNIZED_COMMAND_REPLY = "Unrecognized command.";
// What do_shutdown (act_wiz.cpp) answers an option it does not know.
constexpr std::string_view UNKNOWN_SHUTDOWN_OPTION_REPLY = "Unknown shutdown option.";
// A shutdown with an option do_shutdown does not know, so reaching it stops nothing.
constexpr const char* HARMLESS_SHUTDOWN_LINE = "shutdown foo";

// A player in the scripted room whose level each test sets before typing a command, with the
// shutdown flags kept clear and put back afterwards.
class CommandLevelTest : public ScriptedRoomFixture {
protected:
    void SetUp() override
    {
        ScriptedRoomFixture::SetUp();
        assign_command_pointers();
        m_saved_shutdown = circle_shutdown;
        m_saved_reboot = circle_reboot;
        circle_shutdown = 0;
        circle_reboot = 0;
    }

    void TearDown() override
    {
        circle_shutdown = m_saved_shutdown;
        circle_reboot = m_saved_reboot;
        ScriptedRoomFixture::TearDown();
    }

    // Types <line> as the player, raised to <level>, and returns what the player is sent.
    std::string type_at_level(int level, const char* line)
    {
        m_player.player.level = level;
        char typed[MAX_INPUT_LENGTH] = "";
        std::strncpy(typed, line, sizeof(typed) - 1);
        command_interpreter(&m_player, typed);
        return output();
    }

private:
    // circle_shutdown before the test, put back by TearDown.
    int m_saved_shutdown = 0;
    // circle_reboot before the test, put back by TearDown.
    int m_saved_reboot = 0;
};

} // namespace

// A level 92 immortal does not have shutdown: the interpreter refuses it before do_shutdown runs.
TEST_F(CommandLevelTest, ShutdownIsRefusedBelowLevel93)
{
    const std::string reply = type_at_level(LEVEL_GOD - 1, HARMLESS_SHUTDOWN_LINE);

    EXPECT_NE(reply.find(UNRECOGNIZED_COMMAND_REPLY), std::string::npos) << reply;
    EXPECT_EQ(reply.find(UNKNOWN_SHUTDOWN_OPTION_REPLY), std::string::npos) << reply;
    EXPECT_EQ(circle_shutdown, 0);
}

// A level 93 immortal reaches do_shutdown, which turns down the unknown option and stops nothing.
TEST_F(CommandLevelTest, ShutdownReachesItsHandlerAtLevel93)
{
    const std::string reply = type_at_level(LEVEL_GOD, HARMLESS_SHUTDOWN_LINE);

    EXPECT_NE(reply.find(UNKNOWN_SHUTDOWN_OPTION_REPLY), std::string::npos) << reply;
    EXPECT_EQ(reply.find(UNRECOGNIZED_COMMAND_REPLY), std::string::npos) << reply;
    EXPECT_EQ(circle_shutdown, 0);
    EXPECT_EQ(circle_reboot, 0);
}
