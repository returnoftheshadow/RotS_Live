#include "server_log.h"

#include "rots/log_writer/file_log.h"
#include "rots/log_writer/log_writer.h"
#include "rots/log_writer/standard_error_log.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace {

using log_writer::FileLog;
using log_writer::LogDestination;
using log_writer::LogFile;
using log_writer::LogWriter;
using log_writer::StandardErrorLog;

// Buffer size for the leading timestamp produced by log_time_text().
constexpr std::size_t LOG_TIME_BUFFER_SIZE = 32;

// Both are in the game's data directory, its working directory.
constexpr const char* LAST_COMMANDS_PATH = "last_cmds";
constexpr const char* CRASH_COMMANDS_PATH = "crash_cmds";

StandardErrorLog standard_error_log;

// Never destroyed: a writer that a stalled disk holds up may still use it while the program ends.
// Every write is flushed, so nothing is lost.
FileLog& last_commands_log()
{
    static FileLog& log = *std::make_unique<FileLog>(LAST_COMMANDS_PATH).release();
    return log;
}

// Null while nobody measures the writes. Atomic so signal-handler logging reads it safely.
std::atomic<LogWriteTimer*> write_timer(nullptr);

// Lines go here while it is not null, and to the destinations otherwise. A plain pointer, so that a
// signal handler can take it away.
std::atomic<LogWriter*> line_writer(nullptr);
// Owns the writer from the start until its thread has ended. It outlives line_writer when a crash
// handler gives up on the writer.
std::atomic<LogWriter*> background_log(nullptr);
static_assert(std::atomic<LogWriter*>::is_always_lock_free
        && std::atomic<LogWriteTimer*>::is_always_lock_free,
    "a signal handler needs lock-free pointers");

// Writes the std::string_view referenced by context directly to standard error.
void write_standard_error_line(void* context)
{
    const std::string_view* const line = static_cast<const std::string_view*>(context);
    standard_error_log.write(*line);
}

// Formats the leading timestamp of a log line, such as "Thu Dec 24 14:19:06".
std::string log_time_text()
{
    const std::chrono::system_clock::time_point current_time = std::chrono::system_clock::now();
    const std::time_t now = std::chrono::system_clock::to_time_t(current_time);
    std::array<char, LOG_TIME_BUFFER_SIZE> text { };
    const std::tm* const local_time = std::localtime(&now);
    if (local_time == nullptr) {
        // Logging here would recurse back into log_time_text().
        return std::string();
    }
    const std::size_t length = std::strftime(text.data(), text.size(), "%a %b %e %H:%M:%S", local_time);
    return std::string(text.data(), length);
}

// Formats the trailing text of a log line, substituting "(null)" when text is null.
std::string log_line_end(const char* text)
{
    if (text == nullptr) {
        return " :: (null)\n";
    }
    return std::string(" :: ") + text + "\n";
}

} // namespace

//============================================================================
void set_log_write_timer(LogWriteTimer* timer)
{
    write_timer = timer;
}

//============================================================================
void write_server_log(std::string_view line)
{
    LogWriter* const writer = line_writer;
    if (writer != nullptr) {
        writer->write(LogFile::SERVER_LOG, line);
        return;
    }

    LogWriteTimer* const timer = write_timer;
    if (timer != nullptr) {
        timer->time_write(write_standard_error_line, &line);
        return;
    }
    standard_error_log.write(line);
}

//============================================================================
void write_timestamped_server_log(const char* text)
{
    const std::string timestamp = log_time_text();
    const std::string line_end = log_line_end(text);
    write_server_log(timestamp + line_end);
}

//============================================================================
void write_mudlog_to_server_log(char type, const char* text)
{
    const std::string type_text = std::to_string(type);
    const std::string timestamp = log_time_text();
    const std::string line_end = log_line_end(text);
    write_server_log(type_text + ", " + timestamp + line_end);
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
        write_timestamped_server_log(message.c_str());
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

    std::unique_ptr<LogWriter> started;
    try {
        started = std::make_unique<LogWriter>(server_log, last_commands);
    } catch (const std::system_error& error) {
        const std::string message = std::string("SYSERR: the background log could not start: ") + error.what();
        write_timestamped_server_log(message.c_str());
        return;
    }

    write_timestamped_server_log("Writing the logs in the background.");
    line_writer = started.get();
    background_log = started.release();
}

//============================================================================
bool stop_background_log(std::chrono::milliseconds limit)
{
    LogWriter* const running = background_log;
    if (running == nullptr) {
        return true;
    }

    // Without line_writer a crash handler has given up on the writer. Otherwise a writer that does
    // not finish stays in use: a line written past it could wait for the disk without a limit.
    if (line_writer == nullptr || !running->finish(limit)) {
        return false;
    }

    line_writer = nullptr;
    background_log = nullptr;
    const std::unique_ptr<LogWriter> finished(running);
    return true;
}

//============================================================================
void report_background_log()
{
    LogWriter* const writer = line_writer;
    if (writer == nullptr) {
        return;
    }

    const log_writer::WriteReport report = writer->take_report();
    LogWriteTimer* const timer = write_timer;
    if (timer != nullptr) {
        timer->add_background_writes(report.total_time, report.longest_write);
    }

    if (report.lost_lines > 0) {
        const std::string message = "SYSERR: " + std::to_string(report.lost_lines)
            + " log lines were lost because the disk was too slow.";
        write_timestamped_server_log(message.c_str());
    }
}

//============================================================================
void finish_background_log_in_signal_handler(std::chrono::milliseconds limit)
{
    // Stop calling into the timer from signal context before handing writes to standard error.
    write_timer.store(nullptr);
    // The writer is not destroyed: the code the signal interrupted may be inside it.
    LogWriter* const writer = line_writer.exchange(nullptr);
    if (writer != nullptr) {
        writer->wait_in_signal_handler(limit);
    }
}
