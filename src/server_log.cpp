#include "server_log.h"

#include "crash_report.h"
#include "crash_watchdog.h"
#include "file_log.h"
#include "log_writer.h"
#include "perf_monitor.h"
#include "standard_error_log.h"
#include "utils.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

namespace {

using log_writer::FileLog;
using log_writer::LogDestination;
using log_writer::LogFile;
using log_writer::LogWriter;
using log_writer::StandardErrorLog;

// Both are in the game's data directory, its working directory.
constexpr const char* LAST_COMMANDS_PATH = "last_cmds";
constexpr const char* CRASH_COMMANDS_PATH = "crash_cmds";

// How long a crashing server waits for a slow disk to take its last lines.
constexpr std::chrono::seconds CRASH_LIMIT(5);
// How long it may take in all, with as much time again for the crash report.
constexpr std::chrono::seconds CRASH_TOTAL_LIMIT(10);

StandardErrorLog standard_error_log;

// Never destroyed: a writer that a stalled disk holds up may still use it while the program ends.
// Every write is flushed, so nothing is lost.
FileLog& last_commands_log()
{
    static FileLog& log = *std::make_unique<FileLog>(LAST_COMMANDS_PATH).release();
    return log;
}

// What runs while the logs are written in the background.
struct BackgroundLog {
    BackgroundLog(LogDestination& server_log, LogDestination& last_commands)
        : writer(server_log, last_commands)
    {
    }

    crash_report::CrashWatchdog watchdog;
    LogWriter writer;
};

// Lines go here while it is not null, and to the destinations otherwise. A plain pointer, so that a
// signal handler can take it away.
std::atomic<LogWriter*> line_writer(nullptr);
// Owns the writer and the watchdog from the start until their threads have ended. It outlives
// line_writer when a crash handler gives up on the writer.
std::atomic<BackgroundLog*> background_log(nullptr);
static_assert(std::atomic<LogWriter*>::is_always_lock_free && std::atomic<BackgroundLog*>::is_always_lock_free,
    "a signal handler needs lock-free pointers");

// abort() ends the program as before once this returns.
void handle_abort(int)
{
    finish_background_log_in_signal_handler();
}

// For an exit that does not go through end_program(), such as a failed boot.
void stop_at_exit()
{
    static_cast<void>(stop_background_log());
}

} // namespace

//============================================================================
void write_server_log(std::string_view line)
{
    LogWriter* const writer = line_writer;
    if (writer != nullptr) {
        writer->write(LogFile::SERVER_LOG, line);
        return;
    }

    const PerfLogWriteScope timed_write;
    standard_error_log.write(line);
}

//============================================================================
void write_error_to_server_log(const char* what)
{
    // Read before anything else, which could change it.
    const int error_number = errno;
    const std::string line = std::string(what) + ": " + std::strerror(error_number) + "\n";
    write_server_log(line);
}

//============================================================================
void open_last_commands()
{
    std::error_code error;
    std::filesystem::rename(LAST_COMMANDS_PATH, CRASH_COMMANDS_PATH, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        const std::string message = "SYSERR: could not keep the last run's commands: " + error.message();
        log(message.c_str());
    }
    last_commands_log().start_over();
}

//============================================================================
void write_last_command(std::string_view line)
{
    LogWriter* const writer = line_writer;
    if (writer != nullptr) {
        writer->write(LogFile::LAST_COMMANDS, line);
        return;
    }

    last_commands_log().write(line);
}

//============================================================================
void start_last_commands_over()
{
    LogWriter* const writer = line_writer;
    if (writer != nullptr) {
        writer->start_over(LogFile::LAST_COMMANDS);
        return;
    }

    last_commands_log().start_over();
}

//============================================================================
void start_background_log()
{
    start_background_log(standard_error_log, last_commands_log());
}

//============================================================================
void start_background_log(LogDestination& server_log, LogDestination& last_commands)
{
    if (background_log != nullptr) {
        return;
    }

    std::unique_ptr<BackgroundLog> started;
    try {
        started = std::make_unique<BackgroundLog>(server_log, last_commands);
    } catch (const std::system_error& error) {
        const std::string message = std::string("SYSERR: the background log could not start: ") + error.what();
        log(message.c_str());
        return;
    }

    log("Writing the logs in the background.");
    // With a second thread, a crash inside malloc() leaves its lock taken for ever.
    crash_report::prepare();
    line_writer = &started->writer;
    background_log = started.release();
    std::signal(SIGABRT, handle_abort);
    static const int stops_at_exit = std::atexit(stop_at_exit);
    if (stops_at_exit != 0) {
        log("SYSERR: the background log may lose its last lines when the server stops.");
    }
}

//============================================================================
bool stop_background_log(std::chrono::milliseconds limit)
{
    BackgroundLog* const running = background_log;
    if (running == nullptr) {
        return true;
    }

    // Without line_writer a crash handler has given up on the writer. Otherwise a writer that does
    // not finish stays in use: a line written past it could wait for the disk without a limit.
    if (line_writer == nullptr || !running->writer.finish(limit)) {
        return false;
    }

    line_writer = nullptr;
    std::signal(SIGABRT, SIG_DFL);
    background_log = nullptr;
    const std::unique_ptr<BackgroundLog> finished(running);
    return true;
}

//============================================================================
void end_program(int exit_status, std::chrono::milliseconds limit)
{
    if (!stop_background_log(limit)) {
        // std::exit() could wait for the disk, or for a lock the thread holds.
        std::_Exit(exit_status);
    }
    std::exit(exit_status);
}

//============================================================================
void report_background_log()
{
    LogWriter* const writer = line_writer;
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
bool background_log_thread_runs()
{
    return background_log != nullptr;
}

//============================================================================
void limit_crash_time()
{
    BackgroundLog* const running = background_log;
    if (running != nullptr) {
        running->watchdog.start_countdown(CRASH_TOTAL_LIMIT, EXIT_FAILURE);
    }
}

//============================================================================
void finish_background_log_in_signal_handler()
{
    // The writer is not destroyed: the code the signal interrupted may be inside it.
    LogWriter* const writer = line_writer.exchange(nullptr);
    if (writer != nullptr) {
        writer->wait_in_signal_handler(CRASH_LIMIT);
    }
}
