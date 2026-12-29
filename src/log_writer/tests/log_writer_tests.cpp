#include "rots/log_writer/file_log.h"
#include "rots/log_writer/log_writer.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using log_writer::LogDestination;
using log_writer::LogFile;
using log_writer::LogWriter;
using log_writer::MAX_WAITING_BYTES;
using log_writer::WriteReport;

namespace {

// Longer than any of these writes needs, so that only a broken writer reaches it.
constexpr std::chrono::seconds LONG_WAIT(30);
// Long enough to show that a wait ends at its limit.
constexpr std::chrono::milliseconds SHORT_WAIT(20);

// A log in memory whose disk can be stalled: while it is, a write does not return.
class StallableLog final : public LogDestination {
public:
    void write(std::string_view text) override
    {
        std::unique_lock<std::mutex> lock(guard);
        ++writes_started;
        changed.notify_all();
        changed.wait(lock, [this]() -> bool { return !stalled; });
        contents.append(text);
        writes.emplace_back(text);
    }

    void start_over() override
    {
        const std::scoped_lock lock(guard);
        contents.clear();
    }

    void stall()
    {
        const std::scoped_lock lock(guard);
        stalled = true;
    }

    void recover()
    {
        {
            const std::scoped_lock lock(guard);
            stalled = false;
        }
        changed.notify_all();
    }

    // Waits until the writer is inside its count-th write.
    [[nodiscard]] bool wait_for_write(int count)
    {
        std::unique_lock<std::mutex> lock(guard);
        return changed.wait_for(lock, LONG_WAIT, [&]() -> bool { return writes_started >= count; });
    }

    [[nodiscard]] std::string text()
    {
        const std::scoped_lock lock(guard);
        return contents;
    }

    // The text of each finished write, in order.
    [[nodiscard]] std::vector<std::string> finished_writes()
    {
        const std::scoped_lock lock(guard);
        return writes;
    }

private:
    // Guards every member below.
    std::mutex guard;
    std::condition_variable changed;
    bool stalled = false;
    int writes_started = 0;
    std::string contents;
    std::vector<std::string> writes;
};

// A log whose write waits for the writer it belongs to, as the handler of a crash on the writing
// thread does.
class SelfWaitingLog final : public LogDestination {
public:
    void write(std::string_view) override
    {
        const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        writer.load()->wait_in_signal_handler(LONG_WAIT);
        waited = std::chrono::steady_clock::now() - started;
    }

    void start_over() override { }

    std::atomic<LogWriter*> writer { nullptr };
    // How long the write waited. Read it only once the writer has finished.
    std::chrono::steady_clock::duration waited { 0 };
};

// A log that gives its writer another line at every write, so that something always waits.
class NeverIdleLog final : public LogDestination {
public:
    void write(std::string_view) override
    {
        if (gives_more) {
            writer.load()->write(LogFile::SERVER_LOG, "more\n");
        }
    }

    void start_over() override { }

    std::atomic<LogWriter*> writer { nullptr };
    std::atomic<bool> gives_more { true };
};

class LogWriterTest : public ::testing::Test {
protected:
    // Ends a stall a failed test left behind, so that destroying the writer can finish.
    void TearDown() override
    {
        server_log.recover();
        last_commands.recover();
    }

    // Stalls the server log and leaves the writer inside a write of "stalled\n".
    void stall_in_a_write()
    {
        server_log.stall();
        writer->write(LogFile::SERVER_LOG, "stalled\n");
        ASSERT_TRUE(server_log.wait_for_write(1));
    }

    // Destroyed after the writer, which uses them until then.
    StallableLog server_log;
    StallableLog last_commands;
    std::unique_ptr<LogWriter> writer = std::make_unique<LogWriter>(server_log, last_commands);
};

} // namespace

TEST_F(LogWriterTest, WritesLinesInTheOrderGiven)
{
    std::string expected;
    for (int line_number = 0; line_number < 1000; ++line_number) {
        const std::string line = "line " + std::to_string(line_number) + "\n";
        writer->write(LogFile::SERVER_LOG, line);
        expected += line;
    }

    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(server_log.text(), expected);
}

TEST_F(LogWriterTest, KeepsTheTwoLogsApart)
{
    writer->write(LogFile::SERVER_LOG, "server\n");
    writer->write(LogFile::LAST_COMMANDS, "look\n");

    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(server_log.text(), "server\n");
    EXPECT_EQ(last_commands.text(), "look\n");
}

TEST_F(LogWriterTest, CallerDoesNotWaitForAStalledDisk)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());

    // These calls would never return if they waited: only this thread ends the stall.
    writer->write(LogFile::SERVER_LOG, "one\n");
    writer->write(LogFile::LAST_COMMANDS, "look\n");
    writer->start_over(LogFile::LAST_COMMANDS);
    EXPECT_EQ(server_log.text(), "") << "the disk is still stalled";

    server_log.recover();
    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(server_log.text(), "stalled\none\n");
}

TEST_F(LogWriterTest, WritesTheBacklogOfAStallInOneGo)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    writer->write(LogFile::SERVER_LOG, "one\n");
    writer->write(LogFile::SERVER_LOG, "two\n");
    writer->write(LogFile::SERVER_LOG, "three\n");
    server_log.recover();

    ASSERT_TRUE(writer->finish(LONG_WAIT));
    const std::vector<std::string> expected { "stalled\n", "one\ntwo\nthree\n" };
    EXPECT_EQ(server_log.finished_writes(), expected);
}

TEST_F(LogWriterTest, StartingOverDropsWhatWasWrittenAndWhatWaits)
{
    writer->write(LogFile::LAST_COMMANDS, "written\n");
    ASSERT_TRUE(writer->finish(LONG_WAIT));

    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    writer->write(LogFile::LAST_COMMANDS, "waiting\n");
    writer->start_over(LogFile::LAST_COMMANDS);
    writer->write(LogFile::LAST_COMMANDS, "after\n");
    server_log.recover();

    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(last_commands.text(), "after\n");
    EXPECT_EQ(server_log.text(), "stalled\n") << "the other log keeps its lines";
}

TEST_F(LogWriterTest, DropsNewLinesWhenTooMuchIsWaitingAndReportsThemOnceThereIsRoom)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    const std::string half = std::string(MAX_WAITING_BYTES / 2 - 1, 'x') + "\n";
    writer->write(LogFile::SERVER_LOG, half);
    writer->write(LogFile::LAST_COMMANDS, half);
    writer->write(LogFile::SERVER_LOG, "lost\n");
    writer->write(LogFile::LAST_COMMANDS, "lost\n");
    EXPECT_EQ(writer->take_report().lost_lines, 0u) << "a line about the loss would be lost too";

    server_log.recover();
    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(writer->take_report().lost_lines, 2u);
    EXPECT_EQ(writer->take_report().lost_lines, 0u) << "each loss is reported once";
    EXPECT_EQ(server_log.text(), "stalled\n" + half);
    EXPECT_EQ(last_commands.text(), half);

    writer->write(LogFile::SERVER_LOG, "room again\n");
    ASSERT_TRUE(writer->finish(LONG_WAIT));
    EXPECT_EQ(server_log.text(), "stalled\n" + half + "room again\n");
}

TEST_F(LogWriterTest, FinishGivesUpAtItsLimit)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    EXPECT_FALSE(writer->finish(SHORT_WAIT));

    server_log.recover();
    EXPECT_TRUE(writer->finish(LONG_WAIT));
}

TEST_F(LogWriterTest, FinishDoesNotWaitForLinesGivenLater)
{
    NeverIdleLog never_idle_log;
    LogWriter busy_writer(never_idle_log, last_commands);
    never_idle_log.writer = &busy_writer;
    busy_writer.write(LogFile::SERVER_LOG, "first\n");

    EXPECT_TRUE(busy_writer.finish(LONG_WAIT));
    never_idle_log.gives_more = false;
}

TEST_F(LogWriterTest, SignalHandlerWaitsForTheWritingAndGivesUpAtItsLimit)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    writer->wait_in_signal_handler(SHORT_WAIT);
    EXPECT_EQ(server_log.text(), "") << "the disk is still stalled";

    writer->write(LogFile::SERVER_LOG, "last\n");
    server_log.recover();
    writer->wait_in_signal_handler(LONG_WAIT);
    EXPECT_EQ(server_log.text(), "stalled\nlast\n");
}

TEST_F(LogWriterTest, SignalHandlerOnTheWritingThreadDoesNotWaitForItself)
{
    SelfWaitingLog self_waiting_log;
    LogWriter self_waiting_writer(self_waiting_log, last_commands);
    self_waiting_log.writer = &self_waiting_writer;
    self_waiting_writer.write(LogFile::SERVER_LOG, "crash\n");

    ASSERT_TRUE(self_waiting_writer.finish(2 * LONG_WAIT));
    EXPECT_LT(self_waiting_log.waited, LONG_WAIT);
}

TEST_F(LogWriterTest, ReportsHowLongAStalledWriteTook)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    EXPECT_FALSE(writer->finish(SHORT_WAIT));
    server_log.recover();
    ASSERT_TRUE(writer->finish(LONG_WAIT));

    const WriteReport stalled = writer->take_report();
    EXPECT_GE(stalled.longest_write, SHORT_WAIT);
    EXPECT_GE(stalled.total_time, stalled.longest_write);

    const WriteReport idle = writer->take_report();
    EXPECT_EQ(idle.longest_write.count(), 0) << "a report starts from nothing";
    EXPECT_EQ(idle.total_time.count(), 0);
}

TEST_F(LogWriterTest, DestroyingTheWriterWritesWhatWaits)
{
    ASSERT_NO_FATAL_FAILURE(stall_in_a_write());
    writer->write(LogFile::SERVER_LOG, "last\n");
    writer->write(LogFile::LAST_COMMANDS, "quit\n");
    server_log.recover();
    writer.reset();

    EXPECT_EQ(server_log.text(), "stalled\nlast\n");
    EXPECT_EQ(last_commands.text(), "quit\n");
}

namespace {

// A file in the temporary folder that no other run uses, removed at the end of the test.
class FileLogTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::error_code error;
        const std::filesystem::path folder = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        path = folder / ("rots_file_log_" + std::to_string(std::random_device { }()));
    }

    void TearDown() override
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    [[nodiscard]] std::string text_in_file() const
    {
        std::ifstream file(path);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    std::filesystem::path path;
};

} // namespace

TEST_F(FileLogTest, KeepsEveryLineAsSoonAsItIsWritten)
{
    log_writer::FileLog log(path);
    log.start_over();
    log.write("look\n");
    EXPECT_EQ(text_in_file(), "look\n");
    log.write("north\n");
    EXPECT_EQ(text_in_file(), "look\nnorth\n");
}

TEST_F(FileLogTest, StartingOverEmptiesTheFileAndKeepsLaterLines)
{
    log_writer::FileLog log(path);
    log.start_over();
    log.write("look\n");
    log.start_over();
    EXPECT_EQ(text_in_file(), "");
    log.write("north\n");
    EXPECT_EQ(text_in_file(), "north\n");
}

TEST_F(FileLogTest, WritesNothingBeforeTheFirstStart)
{
    log_writer::FileLog log(path);
    log.write("look\n");

    std::error_code error;
    EXPECT_FALSE(std::filesystem::exists(path, error));
}
