#include "../comm.h"
#include "../protocol.h"
#include "rots/net/rots_net.h"
#include "../structs.h"
#include "../utils.h"

#include "scoped_socket.h"
#include "scripted_socket.h"
#include "socket_test_support.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <vector>

// How many typed lines last_cmds holds now.
extern int iCommands;

SocketType init_socket(sh_int port);
int process_input(struct descriptor_data* descriptor);
int get_from_q(struct txt_q* queue, char* dest);
void flush_queues(struct descriptor_data* descriptor);

namespace {

using socket_test_support::ScriptedSocket;

// IAC NOP: a telnet command the protocol layer drops without answering.
constexpr std::string_view TELNET_NO_OPERATION("\xff\xf1", 2);

// The longest line descriptor_data::last_input holds, leaving room for its NUL.
constexpr std::size_t LONGEST_HISTORY_LINE = MAX_INPUT_LENGTH - 1;

// A connection at the account menu whose socket is `socket`, with its queues emptied and any
// protocol state freed when the test ends.
class ScriptedConnection {
public:
    explicit ScriptedConnection(const ScriptedSocket& socket)
    {
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        descriptor.pos = -1;
        descriptor.connected = CON_ACCTMENU;
        descriptor.descriptor = socket.handle();
        std::snprintf(descriptor.account_name, sizeof(descriptor.account_name), "%s", "acct");
    }

    ~ScriptedConnection()
    {
        flush_queues(&descriptor);
        if (descriptor.pProtocol != nullptr) {
            ProtocolDestroy(descriptor.pProtocol);
        }
    }

    // Gives the connection telnet protocol state, so process_input filters negotiation out of
    // what it reads, as it does for every real connection.
    void use_protocol() { descriptor.pProtocol = ProtocolCreate(); }

    ScriptedConnection(const ScriptedConnection&) = delete;
    ScriptedConnection& operator=(const ScriptedConnection&) = delete;

    // The next complete line process_input() queued, or an empty string when none is waiting.
    std::string next_queued_line()
    {
        char line[MAX_INPUT_LENGTH] = {};
        if (!get_from_q(&descriptor.input, line)) {
            return std::string();
        }
        return line;
    }

    // The connection the test drives; its socket handle is the scripted socket's.
    descriptor_data descriptor {};
};

TEST(WriteToDescriptor, WritesTheWholeTextAndReturnsZero)
{
    ScriptedSocket socket;

    EXPECT_EQ(write_to_descriptor(socket.handle(), "Welcome back.\n\r"), 0);

    EXPECT_EQ(socket.written(), "Welcome back.\n\r");
}

TEST(WriteToDescriptor, KeepsWritingUntilAShortWriteHasSentEverything)
{
    ScriptedSocket socket;
    socket.limit_write_size(4);

    EXPECT_EQ(write_to_descriptor(socket.handle(), "You are hungry.\n\r"), 0);

    EXPECT_EQ(socket.written(), "You are hungry.\n\r");
    EXPECT_EQ(socket.write_calls(), 5);
}

TEST(WriteToDescriptor, ReturnsMinusTwoWhenTheFirstWriteWouldBlock)
{
    ScriptedSocket socket;
    socket.queue_write_would_block();

    EXPECT_EQ(write_to_descriptor(socket.handle(), "Hello"), -2);

    EXPECT_EQ(socket.written(), "");
}

TEST(WriteToDescriptor, ReturnsMinusOneWhenAWriteWouldBlockAfterPartOfTheTextIsSent)
{
    ScriptedSocket socket;
    socket.limit_write_size(3);
    socket.queue_write_success();
    socket.queue_write_would_block();

    // The bytes already sent cannot be taken back, so this is not the retryable -2.
    EXPECT_EQ(write_to_descriptor(socket.handle(), "abcdef"), -1);

    EXPECT_EQ(socket.written(), "abc");
}

TEST(WriteToDescriptor, ReturnsMinusOneWhenTheSocketFails)
{
    ScriptedSocket socket;
    socket.queue_write_failure();

    EXPECT_EQ(write_to_descriptor(socket.handle(), "Hello"), -1);

    EXPECT_EQ(socket.written(), "");
}

TEST(WriteToDescriptor, WritesNothingToAClosedOrInvalidDescriptor)
{
    EXPECT_EQ(write_to_descriptor(static_cast<SocketType>(0), "Hello"), 0);
    EXPECT_EQ(write_to_descriptor(rots_net::INVALID_SOCKET_HANDLE, "Hello"), 0);
}

TEST(ProcessInput, QueuesACompleteLine)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("look\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
}

TEST(ProcessInput, HoldsAPartLineUntilTheRestArrives)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("lo");

    EXPECT_EQ(process_input(&connection.descriptor), 0);
    EXPECT_EQ(connection.next_queued_line(), "");

    socket.queue_input("ok\n");
    EXPECT_EQ(process_input(&connection.descriptor), 1);
    EXPECT_EQ(connection.next_queued_line(), "look");
}

TEST(ProcessInput, KeepsReadingWhileALineArrivesInPieces)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("no");
    socket.queue_input("rth\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "north");
    EXPECT_EQ(socket.read_calls(), 2);
}

TEST(ProcessInput, KeepsReadingAfterAFirstReadThatHeldOnlyTelnetNegotiation)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.use_protocol();
    socket.queue_input(TELNET_NO_OPERATION);
    socket.queue_input("look\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(socket.read_calls(), 2);
}

TEST(ProcessInput, QueuesNothingWhenTheOnlyBytesAreTelnetNegotiation)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.use_protocol();
    socket.queue_input(TELNET_NO_OPERATION);

    EXPECT_EQ(process_input(&connection.descriptor), 0);

    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.buf, "");
    EXPECT_EQ(socket.read_calls(), 2);
    EXPECT_EQ(socket.written(), "");
}

TEST(ProcessInput, HistorySubstitutionCorrectsTheFirstMatchInThePreviousLine)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("tell bob hello bob\n^bob^frodo\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "tell bob hello bob");
    EXPECT_EQ(connection.next_queued_line(), "tell frodo hello bob");
    EXPECT_STREQ(connection.descriptor.last_input, "tell frodo hello bob");
}

TEST(ProcessInput, HistorySubstitutionRefusesTextThePreviousLineDoesNotHold)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("look\n^bob^frodo\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.last_input, "look");
    EXPECT_STREQ(connection.descriptor.output, "Invalid substitution.\n\r");
}

TEST(ProcessInput, HistorySubstitutionAcceptsTheLongestLineThePreviousInputCanHold)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const std::string unchanged_text(LONGEST_HISTORY_LINE - 100, 'a');
    const std::string replacement(100, 'b');
    socket.queue_input("x" + unchanged_text + "\n^x^" + replacement + "\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "x" + unchanged_text);
    EXPECT_EQ(connection.next_queued_line(), replacement + unchanged_text);
    EXPECT_EQ(connection.descriptor.last_input, replacement + unchanged_text);
}

TEST(ProcessInput, HistorySubstitutionRefusesALineOneCharacterTooLong)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const std::string previous_line = "x" + std::string(LONGEST_HISTORY_LINE - 99, 'a');
    socket.queue_input(previous_line + "\n^x^" + std::string(100, 'b') + "\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), previous_line);
    EXPECT_EQ(connection.next_queued_line(), "") << "a line too long to store must not be run";
    EXPECT_EQ(connection.descriptor.last_input, previous_line);
    EXPECT_STREQ(connection.descriptor.output, "That would make the line too long.\n\r");
}

// Each correction used to add to a previous line that was already too long, writing over the
// rest of the connection's data until the server crashed.
TEST(ProcessInput, RepeatedHistorySubstitutionsCannotGrowThePreviousLinePastItsBuffer)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const std::string previous_line(100, 'a');
    const std::string added_text(100, 'b');
    const std::string growing_correction = "^a^" + added_text + "a\n";
    socket.queue_input(previous_line + "\n" + growing_correction + growing_correction + growing_correction);

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), previous_line);
    EXPECT_EQ(connection.next_queued_line(), added_text + previous_line) << "the first correction still fits";
    EXPECT_EQ(connection.next_queued_line(), "") << "the later corrections no longer fit";
    EXPECT_EQ(connection.descriptor.last_input, added_text + previous_line);
    EXPECT_STREQ(connection.descriptor.output,
        "That would make the line too long.\n\rThat would make the line too long.\n\r");
}

TEST(ProcessInput, RunsTheLinesThatArriveWithARefusedHistorySubstitution)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("look\n^bob^frodo\nnorth\nflee\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(connection.next_queued_line(), "north") << "only the refused correction must be dropped";
    EXPECT_EQ(connection.next_queued_line(), "flee");
    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.last_input, "flee");
}

TEST(ProcessInput, RunsTheLinesThatArriveWithAHistorySubstitutionThatIsTooLong)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const std::string previous_line(LONGEST_HISTORY_LINE - 50, 'a');
    socket.queue_input(previous_line + "\n^a^" + std::string(100, 'b') + "\nnorth\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), previous_line);
    EXPECT_EQ(connection.next_queued_line(), "north") << "only the refused correction must be dropped";
    EXPECT_EQ(connection.next_queued_line(), "");
}

TEST(ProcessInput, RepeatsThePreviousLineAfterARefusedHistorySubstitution)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("look\n^bob^frodo\n!\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(connection.next_queued_line(), "");
}

TEST(ProcessInput, HistorySubstitutionWithoutASecondCaretIsRefused)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("look\n^look\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look");
    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.output, "Invalid substitution.\n\r");
}

TEST(ProcessInput, HistorySubstitutionWithNoOldTextAddsToTheStart)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("bob hello\n^^tell \n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "bob hello");
    EXPECT_EQ(connection.next_queued_line(), "tell bob hello");
}

TEST(ProcessInput, HistorySubstitutionWithNoNewTextRemovesTheOldText)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("look north\n^ north^\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "look north");
    EXPECT_EQ(connection.next_queued_line(), "look");
}

TEST(ProcessInput, HistorySubstitutionKeepsLaterCaretsAsPartOfTheNewText)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("say bob\n^bob^one^two^\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), "say bob");
    EXPECT_EQ(connection.next_queued_line(), "say one^two^");
}

// Outside the game, what is typed reaches the login prompts and menus exactly as typed: it may be
// a password, or arrive with one.
class ProcessInputOutsideTheGame : public ::testing::TestWithParam<int> { };

TEST_P(ProcessInputOutsideTheGame, PassesOnTextThatLooksLikeAHistoryCommandUnchanged)
{
    for (const std::string typed_text : { "^look^Secret99", "^Secret99", "!Secret99", "!" }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.descriptor.connected = GetParam();
        std::snprintf(connection.descriptor.last_input, sizeof(connection.descriptor.last_input), "%s", "look");
        socket.queue_input(typed_text + "\n");

        EXPECT_EQ(process_input(&connection.descriptor), 1);

        EXPECT_EQ(connection.next_queued_line(), typed_text);
        EXPECT_STREQ(connection.descriptor.output, "") << "typed " << typed_text;
    }
}

TEST_P(ProcessInputOutsideTheGame, DoesNotKeepTheTextAsThePreviousLine)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = GetParam();
    std::snprintf(connection.descriptor.last_input, sizeof(connection.descriptor.last_input), "%s", "look");
    socket.queue_input("Secret99\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_STREQ(connection.descriptor.last_input, "look");
}

TEST(ProcessInput, PassesOnAPasswordThatArrivesWithTheEmailUnchanged)
{
    for (const std::string password : { "^Secret99", "!Secret99", "Secret99" }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.descriptor.connected = CON_NME;
        socket.queue_input("someone@example.com\n" + password + "\n");

        EXPECT_EQ(process_input(&connection.descriptor), 1);

        EXPECT_EQ(connection.next_queued_line(), "someone@example.com");
        EXPECT_EQ(connection.next_queued_line(), password);
        EXPECT_STREQ(connection.descriptor.last_input, "") << "typed " << password;
        EXPECT_STREQ(connection.descriptor.output, "") << "typed " << password;
    }
}

INSTANTIATE_TEST_SUITE_P(PromptsAndMenus, ProcessInputOutsideTheGame,
    ::testing::Values(CON_NME, CON_NMECNF, CON_SLCT, CON_ACCTSLCT, CON_ACCTMENU, CON_ACCTPWDFAIL));

INSTANTIATE_TEST_SUITE_P(PasswordAndCodePrompts, ProcessInputOutsideTheGame,
    ::testing::Values(CON_PWDNRM, CON_PWDGET, CON_PWDCNF, CON_PWDNQO, CON_PWDNEW, CON_PWDNCNF,
        CON_DELCNF1, CON_ACCTPWD, CON_ACCTNEWPWD, CON_ACCTNEWPWDCNF, CON_ACCTRESETOLD,
        CON_ACCTRESETNEW, CON_ACCTRESETCNF, CON_ACCTLEGPWD, CON_ACCTVERIFY, CON_ACCTDELCNF1,
        CON_ACCTFORGOTCODE, CON_ACCTFORGOTNEW, CON_ACCTFORGOTCNF));

// The longest line the game keeps; it drops the rest of a longer one and says so.
constexpr std::size_t LONGEST_KEPT_LINE = MAX_INPUT_LENGTH - 2;

// How many characters of an unfinished line descriptor_data::buf holds, leaving room for its NUL.
constexpr std::size_t LONGEST_WAITING_LINE = MAX_STRING_LENGTH - 1;

// How often one process_input() call reads at most, and how much each time.
constexpr int READS_IN_ONE_CALL = 8;
constexpr std::size_t BYTES_IN_ONE_READ = MAX_PROTOCOL_BUFFER;

// Every line process_input() has queued, in order.
std::vector<std::string> take_queued_lines(ScriptedConnection& connection)
{
    std::vector<std::string> lines;
    while (connection.descriptor.input.head != nullptr) {
        lines.push_back(connection.next_queued_line());
    }
    return lines;
}

using Lines = std::vector<std::string>;

// Skipping the rest of a line that was too long used to run past the end of the new text into
// what earlier input had left in the buffer, so an old command could run again.
TEST(ProcessInput, AnUnfinishedLineThatIsTooLongDoesNotRunAnOldLineAgain)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input(std::string(300, 'a') + "\nsay ghost\n");
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    ASSERT_EQ(take_queued_lines(connection), (Lines { std::string(LONGEST_KEPT_LINE, 'a'), "say ghost" }));

    socket.queue_input("look\n" + std::string(280, 'b'));
    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), Lines { "look" })
        << "neither the unfinished line nor text left over from earlier input may run";
}

// The end of a too-long line used to run as a command of its own when it arrived later.
TEST(ProcessInput, ALineThatIsTooLongIsOneLineHoweverItArrives)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("look\nsay " + std::string(280, 'b'));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    socket.queue_input("flee");
    ASSERT_EQ(process_input(&connection.descriptor), 0);

    socket.queue_input(" now\nnorth\n");
    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection),
        (Lines { "look", "say " + std::string(LONGEST_KEPT_LINE - 4, 'b'), "north" }));
    EXPECT_EQ(socket.written(), "Line too long.\n\r");
}

TEST(ProcessInput, SkipsTheRestOfAFinishedLineThatIsTooLong)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input(std::string(280, 'b') + "\nnorth\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.next_queued_line(), std::string(MAX_INPUT_LENGTH - 2, 'b'));
    EXPECT_EQ(connection.next_queued_line(), "north");
    EXPECT_EQ(connection.next_queued_line(), "");
}

// The line may be a password, which must not appear on the player's screen or in their client's log.
TEST(ProcessInput, DoesNotShowALineThatIsTooLongOutsideTheGame)
{
    for (const int connection_state : { CON_NME, CON_PWDNRM, CON_ACCTPWD, CON_ACCTFORGOTNEW, CON_SLCT }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.descriptor.connected = connection_state;
        socket.queue_input(std::string(280, 'b') + "\n");

        EXPECT_EQ(process_input(&connection.descriptor), 1) << "connection state " << connection_state;

        EXPECT_EQ(socket.written(), "Line too long.\n\r") << "connection state " << connection_state;
        EXPECT_EQ(connection.next_queued_line(), std::string(MAX_INPUT_LENGTH - 2, 'b'))
            << "connection state " << connection_state;
    }
}

TEST(ProcessInput, ShowsWhatIsKeptOfALineThatIsTooLongInTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(std::string(280, 'b') + "\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    const std::string kept_line(MAX_INPUT_LENGTH - 2, 'b');
    EXPECT_EQ(socket.written(), "Line too long.  Truncated to:\n\r" + kept_line + "\n\r");
    EXPECT_EQ(connection.next_queued_line(), kept_line);
}

// Tests that send many lines: process_input() starts last_cmds over every 200 lines, in the working
// directory, so these tests run in a temporary folder.
class ProcessInputLineLimit : public ::testing::Test {
private:
    rots_tests::TemporaryWorkingDirectory m_folder;
};

// <line_count> one-letter lines, as a client sends them.
std::string short_lines(int line_count)
{
    std::string lines;
    for (int line_number = 0; line_number < line_count; ++line_number) {
        lines += "a\n";
    }
    return lines;
}

TEST_F(ProcessInputLineLimit, KeepsAConnectionOneLineShortOfTheLimitBeforeTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_NME;
    socket.queue_input(short_lines(MAX_LINES_WAITING_BEFORE_GAME - 1));

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(socket.written(), "");
}

TEST_F(ProcessInputLineLimit, ClosesAConnectionWithTooManyLinesWaitingBeforeTheGame)
{
    for (const int connection_state : { CON_NME, CON_ACCTPWD, CON_ACCTMENU, CON_SLCT }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.descriptor.connected = connection_state;
        socket.queue_input(short_lines(MAX_LINES_WAITING_BEFORE_GAME - 1));
        ASSERT_EQ(process_input(&connection.descriptor), 1) << "connection state " << connection_state;

        socket.queue_input("a\n");
        EXPECT_EQ(process_input(&connection.descriptor), -1) << "connection state " << connection_state;

        EXPECT_EQ(socket.written(), "Too many lines waiting. Closing the connection.\n\r");
    }
}

TEST_F(ProcessInputLineLimit, CountsOnlyTheLinesStillWaitingBeforeTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    for (int round = 0; round < 5; ++round) {
        socket.queue_input(short_lines(MAX_LINES_WAITING_BEFORE_GAME - 1));
        ASSERT_EQ(process_input(&connection.descriptor), 1) << "round " << round;
        while (!connection.next_queued_line().empty()) {
        }
    }

    EXPECT_EQ(socket.written(), "");
}

// "step 1" to "step <step_count>", as a client sends a whole route at once.
std::string route(int step_count)
{
    std::string lines;
    for (int step = 1; step <= step_count; ++step) {
        lines += "step " + std::to_string(step) + "\n";
    }
    return lines;
}

TEST_F(ProcessInputLineLimit, KeepsEveryLineUpToTheLimitInTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME));

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    for (int step = 1; step <= MAX_LINES_WAITING_IN_GAME; ++step) {
        EXPECT_EQ(connection.next_queued_line(), "step " + std::to_string(step));
    }
    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.output, "");
}

// The end of the route must not run: the character is not where it expects them to be.
TEST_F(ProcessInputLineLimit, ClearsAllButTheNextLinesAndIgnoresTheRestOfTheBurstInTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 50));

    EXPECT_EQ(process_input(&connection.descriptor), 1) << "the player must stay connected";

    EXPECT_EQ(connection.descriptor.input.line_count, LINES_KEPT_WHEN_CLEARED);
    EXPECT_EQ(connection.next_queued_line(), "step 1");
    EXPECT_EQ(connection.next_queued_line(), "step 2");
    EXPECT_EQ(connection.next_queued_line(), "");
    EXPECT_STREQ(connection.descriptor.output,
        "More than 300 commands waiting: most cleared. Pause before typing more.\n\r");
}

TEST_F(ProcessInputLineLimit, IgnoresABurstThatKeepsArrivingAfterAClear)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);
    const std::string output_after_clear = connection.descriptor.output;
    const int commands_logged = iCommands;

    for (int pulse = 0; pulse < 3; ++pulse) {
        socket.queue_input("north\n^step^walk\n" + std::string(280, 'b') + "\n");
        EXPECT_EQ(process_input(&connection.descriptor), 1) << "pulse " << pulse;
        stop_ignoring_input_after_burst(connection.descriptor);
    }

    EXPECT_EQ(connection.descriptor.input.line_count, LINES_KEPT_WHEN_CLEARED);
    EXPECT_EQ(connection.descriptor.output, output_after_clear) << "the player is told only once";
    EXPECT_EQ(socket.written(), "");
    EXPECT_EQ(iCommands, commands_logged) << "ignored lines must not use up the command log";
    EXPECT_STREQ(connection.descriptor.last_input, "step 301") << "! and ^ must not use an ignored line";
}

TEST_F(ProcessInputLineLimit, DoesNotShowIgnoredLinesToASnooper)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    ScriptedSocket snooper_socket;
    ScriptedConnection snooper_connection(snooper_socket);
    char_data snooper {};
    snooper.desc = &snooper_connection.descriptor;
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);

    connection.descriptor.snoop.snoop_by = &snooper;
    socket.queue_input("ignored flee\n");
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    EXPECT_STREQ(snooper_connection.descriptor.output, "");

    connection.descriptor.ignoring_burst = false;
    socket.queue_input("flee\n");
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    EXPECT_STREQ(snooper_connection.descriptor.output, "% flee\n\r");
}

// The game polls for input before it sleeps, so a steady stream, such as a key held down, is often
// read only every other pulse.
TEST_F(ProcessInputLineLimit, IgnoresABurstThatIsReadOnlyEveryOtherPulse)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);

    for (int round = 0; round < 3; ++round) {
        stop_ignoring_input_after_burst(connection.descriptor);
        socket.queue_input(short_lines(15));
        EXPECT_EQ(process_input(&connection.descriptor), 1) << "round " << round;
        stop_ignoring_input_after_burst(connection.descriptor);
    }

    EXPECT_EQ(connection.descriptor.input.line_count, LINES_KEPT_WHEN_CLEARED);
}

// Someone typing fast, such as repeating "flee", must not be taken for the rest of the burst.
TEST_F(ProcessInputLineLimit, RunsWhatThePlayerTypesOnceTheBurstHasEnded)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);

    for (int pulse = 0; pulse < 2; ++pulse) {
        socket.queue_input("ignored flee\nignored flee\n");
        EXPECT_EQ(process_input(&connection.descriptor), 1);
        stop_ignoring_input_after_burst(connection.descriptor);
    }
    socket.queue_input("flee\nflee\n");
    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(connection.descriptor.input.line_count, LINES_KEPT_WHEN_CLEARED + 2);
    EXPECT_EQ(connection.next_queued_line(), "step 1") << "the kept commands still come first";
    EXPECT_EQ(connection.next_queued_line(), "step 2");
    EXPECT_EQ(connection.next_queued_line(), "flee");
    EXPECT_EQ(connection.next_queued_line(), "flee");
    EXPECT_EQ(connection.next_queued_line(), "");
}

TEST_F(ProcessInputLineLimit, EndsTheBurstWhenTwoPulsesBringOneLineTooFew)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);

    socket.queue_input(short_lines(3));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);
    EXPECT_TRUE(connection.descriptor.ignoring_burst);
    socket.queue_input(short_lines(BURST_LINES_IN_TWO_PULSES - 1 - 3));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    stop_ignoring_input_after_burst(connection.descriptor);

    EXPECT_FALSE(connection.descriptor.ignoring_burst);
}

// The rest of a burst must not choose from the menu when one of the kept commands was "quit".
TEST_F(ProcessInputLineLimit, IgnoresTheRestOfTheBurstWhenThePlayerLeavesTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input(route(MAX_LINES_WAITING_IN_GAME + 1));
    ASSERT_EQ(process_input(&connection.descriptor), 1);
    flush_queues(&connection.descriptor);

    connection.descriptor.connected = CON_SLCT;
    socket.queue_input(route(MAX_LINES_WAITING_BEFORE_GAME * 2));

    EXPECT_EQ(process_input(&connection.descriptor), 1);
    EXPECT_EQ(connection.next_queued_line(), "");
}

TEST(ClearQueueAfter, KeepsTheFirstLinesAndTakesNewOnes)
{
    struct ClearCase {
        int lines_queued;
        int lines_to_keep;
        int lines_removed;
    };
    for (const ClearCase& clear_case : { ClearCase { 0, 0, 0 }, ClearCase { 0, 2, 0 }, ClearCase { 1, 0, 1 },
             ClearCase { 1, 2, 0 }, ClearCase { 2, 2, 0 }, ClearCase { 3, 2, 1 }, ClearCase { 5, 0, 5 } }) {
        SCOPED_TRACE(std::to_string(clear_case.lines_queued) + " lines queued, "
            + std::to_string(clear_case.lines_to_keep) + " to keep");
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        txt_q& queue = connection.descriptor.input;
        for (int line_number = 1; line_number <= clear_case.lines_queued; ++line_number) {
            std::string line = "line " + std::to_string(line_number);
            write_to_q(line.data(), &queue);
        }

        clear_queue_after(queue, clear_case.lines_to_keep);

        const int lines_kept = clear_case.lines_queued - clear_case.lines_removed;
        EXPECT_EQ(queue.line_count, lines_kept);
        std::string new_line = "new line";
        write_to_q(new_line.data(), &queue);
        for (int line_number = 1; line_number <= lines_kept; ++line_number) {
            EXPECT_EQ(connection.next_queued_line(), "line " + std::to_string(line_number));
        }
        EXPECT_EQ(connection.next_queued_line(), "new line");
        EXPECT_EQ(connection.next_queued_line(), "");
        EXPECT_EQ(queue.line_count, 0);
    }
}

// Reads everything the test has queued, as the pulses after it would; false when process_input()
// says to close the connection.
bool read_everything(ScriptedConnection& connection, const ScriptedSocket& socket)
{
    int calls_that_read_nothing = 0;
    while (calls_that_read_nothing < 2) {
        const int reads_before = socket.read_calls();
        const int result = process_input(&connection.descriptor);
        if (result == -1) {
            return false;
        }
        const bool only_found_nothing = result == 0 && socket.read_calls() == reads_before + 1;
        calls_that_read_nothing = only_found_nothing ? calls_that_read_nothing + 1 : 0;
    }
    return true;
}

// <row_count> numbered lines of <row_length> characters, as a client pastes them.
Lines numbered_rows(int row_count, std::size_t row_length)
{
    Lines rows;
    for (int row = 1; row <= row_count; ++row) {
        std::string text = "say row " + std::to_string(row) + " ";
        text.resize(row_length, 'x');
        rows.push_back(text);
    }
    return rows;
}

std::string as_typed(const Lines& lines)
{
    std::string typed;
    for (const std::string& line : lines) {
        typed += line + "\n";
    }
    return typed;
}

// The next tests pin what every player's typing relies on, whatever the reads look like.

TEST_F(ProcessInputLineLimit, ReadsTheSameLinesWhereverTheInputIsSplit)
{
    const std::string typed = "north\nsay cost $5\nsay helo\blo\nkill orc\n" + std::string(250, 'a')
        + "\bbb\n\b\blook\n";
    const Lines expected { "north", "say cost $$5", "say hello", "kill orc", std::string(249, 'a') + "bb",
        "look" };
    for (std::size_t piece_length = 1; piece_length <= typed.size(); ++piece_length) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.use_protocol();
        for (std::size_t start = 0; start < typed.size(); start += piece_length) {
            socket.queue_input(typed.substr(start, piece_length));
        }

        ASSERT_TRUE(read_everything(connection, socket));

        ASSERT_EQ(take_queued_lines(connection), expected) << "in pieces of " << piece_length;
    }
}

TEST(ProcessInput, KeepsALineOfExactlyTheLongestLength)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    const std::string longest(LONGEST_KEPT_LINE, 'a');
    socket.queue_input(longest + "\nlook\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), (Lines { longest, "look" }));
    EXPECT_EQ(socket.written(), "") << "nothing was dropped, so nothing is said";
}

TEST(ProcessInput, TakesAnyLineEndingAndSkipsBlankLinesBehindALine)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("\nnorth\r\neast\n\r\n\nsouth\rwest\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), (Lines { "", "north", "east", "south", "west" }));
}

TEST(ProcessInput, DropsTelnetNegotiationFromTheMiddleOfALine)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.use_protocol();
    socket.queue_input("no" + std::string(TELNET_NO_OPERATION) + "rth\nea");
    socket.queue_input(std::string(TELNET_NO_OPERATION));
    socket.queue_input("st\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), (Lines { "north", "east" }));
}

// One connection must not hold up a pulse, and a lost connection must be noticed as soon.
TEST(ProcessInput, ReadsNoMoreThanItsShareInOneCall)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input(std::string(BYTES_IN_ONE_READ * (READS_IN_ONE_CALL + 2), 'a'));

    process_input(&connection.descriptor);

    EXPECT_EQ(socket.read_calls(), READS_IN_ONE_CALL);
}

TEST(ProcessInput, StopsReadingWhenAReadEndsWithEnter)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("north\n");
    socket.queue_input("east\n");

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(socket.read_calls(), 1);
    EXPECT_EQ(take_queued_lines(connection), Lines { "north" });
}

TEST(ProcessInput, NoticesAClosedConnectionInTheCallThatReachesIt)
{
    for (const std::size_t bytes_before_the_close : { 10u, 3000u, 9000u, 14000u }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        socket.queue_input(std::string(bytes_before_the_close, 'a'));
        socket.queue_end_of_file();

        EXPECT_EQ(process_input(&connection.descriptor), -1) << bytes_before_the_close;
    }
}

// What follows used to lose text: the reads of one call bring more than the buffer holds.

TEST_F(ProcessInputLineLimit, KeepsEveryLineOfAPasteBiggerThanTheBuffer)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.use_protocol();
    connection.descriptor.connected = CON_PLYNG;
    const Lines rows = numbered_rows(130, 116);
    ASSERT_GT(as_typed(rows).size(), LONGEST_WAITING_LINE);
    ASSERT_LT(as_typed(rows).size(), BYTES_IN_ONE_READ * READS_IN_ONE_CALL);
    socket.queue_input(as_typed(rows));

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), rows);
    EXPECT_EQ(socket.written(), "");
    EXPECT_STREQ(connection.descriptor.output, "");
}

TEST_F(ProcessInputLineLimit, KeepsEveryLineOfAPasteThatTakesSeveralCalls)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const Lines rows = numbered_rows(MAX_LINES_WAITING_IN_GAME, 200);
    ASSERT_GT(as_typed(rows).size(), BYTES_IN_ONE_READ * READS_IN_ONE_CALL * 3);
    socket.queue_input(as_typed(rows));

    ASSERT_TRUE(read_everything(connection, socket));

    EXPECT_EQ(take_queued_lines(connection), rows);
}

// Such a paste used to go in with gaps and no word of it.
TEST_F(ProcessInputLineLimit, ClearsAPasteBiggerThanTheBufferThatIsOverTheLimit)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    const Lines rows = numbered_rows(MAX_LINES_WAITING_IN_GAME + 1, 40);
    ASSERT_GT(as_typed(rows).size(), LONGEST_WAITING_LINE);
    socket.queue_input(as_typed(rows));

    EXPECT_EQ(process_input(&connection.descriptor), 1);

    EXPECT_EQ(take_queued_lines(connection), (Lines { rows[0], rows[1] }));
    EXPECT_STREQ(connection.descriptor.output,
        "More than 300 commands waiting: most cleared. Pause before typing more.\n\r");
}

TEST_F(ProcessInputLineLimit, ReadsTheSameLinesWhereverALineThatIsTooLongIsSplit)
{
    const std::string typed = "north\n" + std::string(300, 'c') + "\nlook\n";
    const Lines expected { "north", std::string(LONGEST_KEPT_LINE, 'c'), "look" };
    for (std::size_t piece_length = 1; piece_length <= typed.size(); ++piece_length) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        for (std::size_t start = 0; start < typed.size(); start += piece_length) {
            socket.queue_input(typed.substr(start, piece_length));
        }

        ASSERT_TRUE(read_everything(connection, socket));

        ASSERT_EQ(take_queued_lines(connection), expected) << "in pieces of " << piece_length;
        ASSERT_EQ(socket.written(), "Line too long.\n\r") << "in pieces of " << piece_length;
    }
}

// The connection used to stop hearing the player for good.
TEST(ProcessInput, HearsThePlayerAgainAfterALineThatFillsTheBuffer)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    socket.queue_input("say " + std::string(9000, 'b'));
    ASSERT_EQ(process_input(&connection.descriptor), 1);

    const std::string kept_line = "say " + std::string(LONGEST_KEPT_LINE - 4, 'b');
    EXPECT_EQ(take_queued_lines(connection), Lines { kept_line });
    const std::string notice = "Line too long.  Truncated to:\n\r" + kept_line + "\n\r";
    EXPECT_EQ(socket.written(), notice);

    socket.queue_input(std::string(20000, 'b'));
    ASSERT_TRUE(read_everything(connection, socket));
    EXPECT_EQ(take_queued_lines(connection), Lines {}) << "the rest of the line is dropped";
    socket.queue_input("end of it\r\nlook\n");
    ASSERT_TRUE(read_everything(connection, socket));

    EXPECT_EQ(take_queued_lines(connection), Lines { "look" });
    EXPECT_EQ(socket.written(), notice) << "the player is told once";
}

TEST(ProcessInput, CutsAnUnfinishedLineOnlyWhenTheBufferIsFull)
{
    for (const std::size_t line_length : { LONGEST_WAITING_LINE, LONGEST_WAITING_LINE + 1 }) {
        const bool is_cut = line_length > LONGEST_WAITING_LINE;
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        socket.queue_input(std::string(line_length, 'b'));
        EXPECT_EQ(process_input(&connection.descriptor), is_cut ? 1 : 0) << line_length;
        EXPECT_EQ(connection.descriptor.input.line_count, is_cut ? 1 : 0) << line_length;

        socket.queue_input("\nlook\n");
        EXPECT_EQ(process_input(&connection.descriptor), 1) << line_length;

        EXPECT_EQ(take_queued_lines(connection), (Lines { std::string(LONGEST_KEPT_LINE, 'b'), "look" }))
            << line_length;
        EXPECT_EQ(socket.written(), "Line too long.\n\r") << line_length;
    }
}

TEST(ProcessInput, AFullBufferOfBackspacesDoesNotStopTheConnection)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input("say hi" + std::string(9000, '\b') + "\nlook\n");

    ASSERT_TRUE(read_everything(connection, socket));

    EXPECT_EQ(take_queued_lines(connection), (Lines { "", "look" }));
    EXPECT_EQ(socket.written(), "Line too long.\n\r") << "the player is told that part of it was dropped";
}

TEST_F(ProcessInputLineLimit, SaysNothingAboutALineThatFillsTheBufferDuringAnIgnoredBurst)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.connected = CON_PLYNG;
    connection.descriptor.ignoring_burst = true;
    socket.queue_input(std::string(9000, 'b') + "\nnorth\n");

    ASSERT_TRUE(read_everything(connection, socket));

    EXPECT_EQ(take_queued_lines(connection), Lines {});
    EXPECT_EQ(socket.written(), "");
}

TEST_F(ProcessInputLineLimit, ClosesAConnectionThatPastesPastTheBufferBeforeTheGame)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_input(as_typed(numbered_rows(100, 200)));

    EXPECT_EQ(process_input(&connection.descriptor), -1);

    EXPECT_EQ(connection.descriptor.input.line_count, MAX_LINES_WAITING_BEFORE_GAME);
}

// A blank line stops a spell the moment it arrives, without waiting behind other commands.
TEST_F(ProcessInputLineLimit, ABlankLineStopsASpellAtOnce)
{
    char player_name[] = "caster";
    char_data caster {};
    caster.player.name = player_name;
    for (const std::string typed : { "\n", "say hi\n" }) {
        ScriptedSocket socket;
        ScriptedConnection connection(socket);
        connection.descriptor.connected = CON_PLYNG;
        connection.descriptor.character = &caster;
        SET_BIT(caster.specials.affected_by, AFF_WAITWHEEL);
        caster.delay.wait_value = 5;
        socket.queue_input(typed);

        EXPECT_EQ(process_input(&connection.descriptor), 1);

        EXPECT_EQ(caster.delay.wait_value, typed == "\n" ? 0 : 5) << typed;
        connection.descriptor.character = nullptr;
    }
}

// Something a client can send, or a pulse of the game going by.
struct InputEvent {
    const char* name;
    // What the client sends; # stands for the number of the event. Empty for a pulse.
    std::string bytes;
    int times = 1;
};

// One order of input events played on a connection, with what a plain reading of the bytes says the
// lines are, and the lines the game ran.
class InputOrder {
public:
    explicit InputOrder(int connection_state)
        : m_connection(m_socket)
    {
        m_connection.use_protocol();
        m_connection.descriptor.connected = connection_state;
        m_connection.descriptor.character = &m_player;
        m_player.player.name = m_player_name;
    }

    void play(const InputEvent& event)
    {
        if (event.bytes.empty()) {
            pass_pulse();
            return;
        }
        std::string sent;
        for (int time = 0; time < event.times; ++time) {
            std::string bytes = event.bytes;
            const std::size_t number_position = bytes.find('#');
            if (number_position != std::string::npos) {
                bytes.replace(number_position, 1, std::to_string(++m_last_number));
            }
            sent += bytes;
        }
        m_sent += sent;
        m_socket.queue_input(sent);
    }

    // Lets the game catch up, then types one more line. Returns the first rule that does not hold,
    // or an empty string.
    std::string finish()
    {
        send("\n");
        run_until_quiet();
        const std::string probe = "say probe";
        send(probe + "\n");
        run_until_quiet();
        const std::string told = m_connection.descriptor.output + m_socket.written();
        if (m_is_closed) {
            return contains(told, "Too many lines waiting. Closing the connection.") ? "" : "closed without a reason";
        }
        if (m_ran.empty() || m_ran.back() != probe) {
            return "the player is not heard any more";
        }

        // Each line that ran must be the next one sent, or one after it when some were cleared.
        const Lines sent_lines = lines_sent();
        std::size_t next_sent = 0;
        bool was_line_cut = false;
        for (const std::string& ran : m_ran) {
            std::size_t match = next_sent;
            while (match < sent_lines.size() && sent_lines[match].substr(0, LONGEST_KEPT_LINE) != ran) {
                ++match;
            }
            if (match == sent_lines.size()) {
                return "a line ran that was not sent, or ran again: " + ran.substr(0, 40);
            }
            if (match > next_sent && !contains(told, "commands waiting: most cleared")) {
                return "a line was lost without a word: " + sent_lines[next_sent].substr(0, 40);
            }
            was_line_cut = was_line_cut || sent_lines[match].size() > LONGEST_KEPT_LINE;
            next_sent = match + 1;
        }
        if (was_line_cut && !contains(told, "Line too long.")) {
            return "a line was cut without a word";
        }
        return "";
    }

private:
    static bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

    void send(const std::string& bytes)
    {
        m_sent += bytes;
        m_socket.queue_input(bytes);
    }

    // One pulse as game_loop() has it: what has arrived is read, then one line runs.
    void pass_pulse()
    {
        if (m_is_closed) {
            return;
        }
        if (process_input(&m_connection.descriptor) < 0) {
            m_is_closed = true;
            return;
        }
        stop_ignoring_input_after_burst(m_connection.descriptor);
        const std::string line = m_connection.next_queued_line();
        if (!line.empty()) {
            m_ran.push_back(line);
        }
    }

    // Until a second has passed with nothing to read or run.
    void run_until_quiet()
    {
        constexpr int PULSES_IN_A_SECOND = 4;
        for (int quiet_pulses = 0; quiet_pulses < PULSES_IN_A_SECOND && !m_is_closed;) {
            const std::size_t bytes_waiting = m_socket.unread_bytes();
            const int lines_waiting = m_connection.descriptor.input.line_count;
            pass_pulse();
            quiet_pulses = bytes_waiting == 0 && lines_waiting == 0 ? quiet_pulses + 1 : 0;
        }
    }

    // The lines of everything sent, blank ones left out.
    Lines lines_sent() const
    {
        Lines lines;
        std::string line;
        for (std::size_t position = 0; position < m_sent.size(); ++position) {
            const char character = m_sent[position];
            if (m_sent.compare(position, TELNET_NO_OPERATION.size(), TELNET_NO_OPERATION) == 0) {
                position += TELNET_NO_OPERATION.size() - 1;
            } else if (character != '\n' && character != '\r') {
                line += character;
            } else if (!line.empty()) {
                lines.push_back(line);
                line.clear();
            }
        }
        return lines;
    }

    char m_player_name[8] = "typist";
    char_data m_player {};
    ScriptedSocket m_socket;
    ScriptedConnection m_connection;
    // Every byte the client has sent.
    std::string m_sent;
    // The lines the game took from the queue, blank ones left out.
    Lines m_ran;
    int m_last_number = 0;
    bool m_is_closed = false;
};

// Whatever arrives in whatever pieces, each line runs once, whole and in order, or the player is told;
// and the player is always heard again.
TEST_F(ProcessInputLineLimit, EveryOrderOfInputRunsEachLineOnceOrSaysWhyNot)
{
    const std::vector<InputEvent> events = {
        { "a pulse", "" },
        { "a line", "say #\n" },
        { "a line ended by CR LF", "say #\r\n" },
        { "a line ended by CR", "say #\r" },
        { "part of a line", "say #" },
        { "Enter", "\n" },
        { "a long line", "say # " + std::string(300, 'x') + "\n" },
        { "part of a long line", "say # " + std::string(300, 'y') },
        { "an endless line", "say # " + std::string(9000, 'z') },
        { "more than one call reads", "say # " + std::string(20000, 'w') },
        { "a telnet command", std::string(TELNET_NO_OPERATION) },
        { "six lines", "say #\n", 6 },
        { "a big paste", "say # " + std::string(110, 'v') + "\n", 130 },
        { "a burst", "say #\n", 320 },
    };
    const char* depth_setting = std::getenv("ROTS_EVENT_DEPTH");
    const int depth = depth_setting != nullptr ? std::atoi(depth_setting) : 3;

    int broken_orders = 0;
    for (const int connection_state : { CON_PLYNG, CON_ACCTMENU }) {
        for (int length = 1; length <= depth; ++length) {
            std::vector<std::size_t> order(length, 0);
            bool has_more = true;
            while (has_more) {
                InputOrder input_order(connection_state);
                std::string description = connection_state == CON_PLYNG ? "in the game" : "at the menu";
                for (const std::size_t event : order) {
                    input_order.play(events[event]);
                    description += std::string(", ") + events[event].name;
                }
                const std::string problem = input_order.finish();
                if (!problem.empty() && ++broken_orders <= 20) {
                    ADD_FAILURE() << problem << ": " << description;
                }
                // Counts up through the orders of this length.
                int position = length - 1;
                while (position >= 0 && ++order[position] == events.size()) {
                    order[position--] = 0;
                }
                has_more = position >= 0;
            }
        }
    }
    EXPECT_EQ(broken_orders, 0);
}

TEST(ProcessInput, ReturnsZeroWhenNothingHasArrived)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);

    EXPECT_EQ(process_input(&connection.descriptor), 0);

    EXPECT_EQ(socket.read_calls(), 1);
}

TEST(ProcessInput, ReturnsMinusOneWhenThePeerHasClosed)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_end_of_file();

    EXPECT_EQ(process_input(&connection.descriptor), -1);
}

TEST(ProcessInput, ReturnsMinusOneWhenTheSocketFails)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    socket.queue_read_failure();

    EXPECT_EQ(process_input(&connection.descriptor), -1);
}

TEST(ProcessInput, ReadsNothingFromAClosedDescriptor)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.descriptor = 0;

    EXPECT_EQ(process_input(&connection.descriptor), 0);
}

TEST(ProcessInput, WaitsForTheRestOfASplitProxyHeader)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.waiting_for_proxy_header = true;
    socket.queue_input(std::string_view("\x7f\x00", 2));

    EXPECT_EQ(process_input(&connection.descriptor), 0);

    EXPECT_TRUE(connection.descriptor.waiting_for_proxy_header);
    EXPECT_EQ(connection.descriptor.proxy_peer_bytes_read, 2);
    EXPECT_EQ(socket.written(), "");
}

TEST(ProcessInput, ReturnsMinusOneWhenThePeerClosesDuringTheProxyHeader)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.waiting_for_proxy_header = true;
    socket.queue_input(std::string_view("\x7f", 1));
    socket.queue_end_of_file();

    EXPECT_EQ(process_input(&connection.descriptor), -1);

    EXPECT_EQ(socket.written(), "");
}

TEST(ProcessInput, ReturnsMinusOneWhenTheSocketFailsDuringTheProxyHeader)
{
    ScriptedSocket socket;
    ScriptedConnection connection(socket);
    connection.descriptor.waiting_for_proxy_header = true;
    socket.queue_read_failure();

    EXPECT_EQ(process_input(&connection.descriptor), -1);

    EXPECT_EQ(socket.written(), "");
}

} // namespace

namespace {
// Record the descriptor only on the thread injecting the listen failure.
thread_local bool fail_listen = false;
thread_local int failed_handle = -1;
}

extern "C" int __real_listen(int handle, int backlog);

extern "C" int __wrap_listen(int handle, int backlog)
{
    if (fail_listen) {
        failed_handle = handle;
        errno = EOPNOTSUPP;
        return -1;
    }
    return __real_listen(handle, backlog);
}

TEST(Listener, ClosesTheSocketAndReportsListenFailureSeparatelyFromBindFailure)
{
    failed_handle = -1;
    fail_listen = true;
    const rots_net::ListenerResult listener = rots_net::open_listener(htonl(INADDR_LOOPBACK), 0, 3);
    fail_listen = false;
    ASSERT_GE(failed_handle, 0);
    if (rots_net::is_valid_socket(listener.handle)) {
        rots_net::close_socket(listener.handle);
        FAIL() << "listen failed but the adapter returned a socket";
    }
    EXPECT_EQ(rots_net::INVALID_SOCKET_HANDLE, listener.handle);
    EXPECT_FALSE(listener.bind_failed);
    EXPECT_STREQ("listen", listener.operation);
    EXPECT_EQ(EOPNOTSUPP, listener.error);
    const int flags = fcntl(failed_handle, F_GETFD);
    const int error = errno;
    EXPECT_EQ(-1, flags);
    EXPECT_EQ(EBADF, error);
}

TEST(Listener, FailedListenNowStopsStartupInsteadOfReturningTheBoundSocket)
{
    rots_tests::TemporaryWorkingDirectory sandbox;
    ASSERT_FALSE(HasFailure());
    ASSERT_TRUE(std::filesystem::create_directory("server"));
    EXPECT_EXIT(
        {
            std::filesystem::current_path("server");
            fail_listen = true;
            const SocketType listener = init_socket(0);
            rots_net::close_socket(listener);
            std::_Exit(2);
        },
        ::testing::ExitedWithCode(1), "listen:");
    EXPECT_FALSE(std::filesystem::exists(".killscript"));
}

TEST(Listener, OccupiedPortStillCreatesTheBindFailureMarker)
{
    rots_tests::TemporaryWorkingDirectory sandbox;
    ASSERT_FALSE(HasFailure());
    ASSERT_TRUE(std::filesystem::create_directory("server"));
    std::uint16_t port = 0;
    const socket_test_support::ScopedSocket listener(socket_test_support::open_loopback_listener(port));
    ASSERT_TRUE(listener.is_valid());
    EXPECT_EXIT(
        {
            std::filesystem::current_path("server");
            const SocketType duplicate = init_socket(static_cast<sh_int>(port));
            rots_net::close_socket(duplicate);
            std::_Exit(2);
        },
        ::testing::ExitedWithCode(1), "bind:");
    EXPECT_TRUE(std::filesystem::is_regular_file(".killscript"));
}
