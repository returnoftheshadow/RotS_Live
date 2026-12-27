#include "server_log.h"

#include "comm.h"
#include "log_writer.h"
#include "perf_monitor.h"
#include "utils.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <system_error>

namespace {

using log_writer::LogFile;
using log_writer::LogWriter;

// How long a stopping server waits for a slow disk to take its last lines.
constexpr std::chrono::seconds STOP_LIMIT(60);
// How long a crashing server does.
constexpr std::chrono::seconds CRASH_LIMIT(5);

// The server log. The script that starts the game sends standard error to a file.
class StandardErrorLog : public log_writer::LogDestination {
public:
    // Standard error has no buffer, so the text is on its way when this returns.
    void write(std::string_view text) override { fwrite(text.data(), sizeof(char), text.size(), stderr); }

    // The server log is never emptied while the game runs.
    void start_over() override { }
};

// The file fpCommand has open.
class LastCommandsLog : public log_writer::LogDestination {
public:
    void write(std::string_view text) override
    {
        if (fpCommand == nullptr) {
            return;
        }
        fwrite(text.data(), sizeof(char), text.size(), fpCommand);
        fflush(fpCommand);
    }

    void start_over() override
    {
        if (fpCommand != nullptr) {
            fclose(fpCommand);
        }
        fpCommand = fopen("last_cmds", "w");
    }
};

StandardErrorLog standard_error_log;
LastCommandsLog last_commands_log;

// The background log while it is on, otherwise null. It owns the writer; it is a plain pointer so
// that a signal handler can take it away.
std::atomic<LogWriter*> background_log(nullptr);
static_assert(std::atomic<LogWriter*>::is_always_lock_free, "a signal handler needs a lock-free pointer");

// abort() ends the program as before once this returns.
void handle_abort(int)
{
    finish_background_log_in_signal_handler();
}

} // namespace

//============================================================================
void write_server_log(std::string_view line)
{
    LogWriter* const writer = background_log;
    if (writer != nullptr) {
        writer->write(LogFile::SERVER_LOG, line);
        return;
    }

    const PerfLogWriteScope timed_write;
    standard_error_log.write(line);
}

//============================================================================
void write_last_command(std::string_view line)
{
    LogWriter* const writer = background_log;
    if (writer != nullptr) {
        writer->write(LogFile::LAST_COMMANDS, line);
        return;
    }

    last_commands_log.write(line);
}

//============================================================================
void start_last_commands_over()
{
    LogWriter* const writer = background_log;
    if (writer != nullptr) {
        writer->start_over(LogFile::LAST_COMMANDS);
        return;
    }

    last_commands_log.start_over();
}

//============================================================================
void start_background_log()
{
    if (background_log != nullptr) {
        return;
    }

    std::unique_ptr<LogWriter> writer;
    try {
        writer = std::make_unique<LogWriter>(standard_error_log, last_commands_log);
    } catch (const std::system_error& error) {
        const std::string message = std::string("SYSERR: the background log could not start: ") + error.what();
        log(message.c_str());
        return;
    }

    log("Writing the logs in the background.");
    background_log = writer.release();
    signal(SIGABRT, handle_abort);
    static const int stops_at_exit = std::atexit(stop_background_log);
    if (stops_at_exit != 0) {
        log("SYSERR: the background log may lose its last lines when the server stops.");
    }
}

//============================================================================
void stop_background_log()
{
    LogWriter* const writer = background_log;
    if (writer == nullptr) {
        return;
    }

    const bool finished = writer->finish(STOP_LIMIT);
    background_log = nullptr;
    signal(SIGABRT, SIG_DFL);
    if (finished) {
        const std::unique_ptr<LogWriter> finished_writer(writer);
    }
    // A writer that did not finish is left as it is: destroying it would wait for the disk without
    // a limit.
}

//============================================================================
void report_background_log()
{
    LogWriter* const writer = background_log;
    if (writer == nullptr) {
        return;
    }

    const log_writer::WriteReport report = writer->take_report();
    perf_add_background_log_writes(report.total_time.count(), report.longest_write.count());
    if (report.lost_lines > 0) {
        const std::string message = "SYSERR: " + std::to_string(report.lost_lines)
            + " log lines were lost because the disk was too slow.";
        log(message.c_str());
    }
}

//============================================================================
void finish_background_log_in_signal_handler()
{
    // The writer is never destroyed: the code the signal interrupted may be inside it.
    LogWriter* const writer = background_log.exchange(nullptr);
    if (writer != nullptr) {
        writer->wait_in_signal_handler(CRASH_LIMIT);
    }
}
