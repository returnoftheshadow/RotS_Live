#ifndef LOG_WRITER_H
#define LOG_WRITER_H

#include "rots/log_writer/log_destination.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace log_writer {

// The logs a LogWriter keeps.
enum class LogFile {
    SERVER_LOG,
    LAST_COMMANDS
};

// How many logs there are.
inline constexpr std::size_t LOG_FILE_COUNT = 2;

// Text a LogWriter holds before it drops new lines, over all its logs. The text being written at
// that moment is not counted.
inline constexpr std::size_t MAX_WAITING_BYTES = 4 * 1024 * 1024;

// What a LogWriter did since the last report.
struct WriteReport {
    // Time spent writing, and the longest single write.
    std::chrono::microseconds total_time { 0 };
    std::chrono::microseconds longest_write { 0 };
    // Lines dropped because too much text was waiting.
    std::uint32_t lost_lines = 0;
};

// Writes log lines in order without making the caller wait for the disk. A thread of its own
// writes whatever is waiting in one go, so lines are batched only while the disk is slow.
class LogWriter {
public:
    // Starts the writing thread. Both destinations must outlive the writer, and nothing else may
    // use them until it is destroyed. Throws std::system_error when no thread can be started.
    LogWriter(LogDestination& server_log, LogDestination& last_commands);

    // Waits, without a limit, until everything is written.
    ~LogWriter();

    // A copy would share the writing thread.
    LogWriter(const LogWriter&) = delete;
    LogWriter& operator=(const LogWriter&) = delete;

    // Adds line, which ends in a newline, to the end of a log. Drops it instead when too much
    // text is waiting.
    void write(LogFile file, std::string_view line);

    // Empties a log. Lines already given to it and not yet written are dropped with the rest.
    void start_over(LogFile file);

    // Waits until everything given so far is written. False if that takes longer than limit.
    [[nodiscard]] bool finish(std::chrono::milliseconds limit);

    // As finish(), for a signal handler: it takes no lock, because the code the signal
    // interrupted may hold it. Returns at once on the writing thread, which cannot wait for itself.
    void wait_in_signal_handler(std::chrono::milliseconds limit) const;

    // Returns what happened since the last call. Lost lines are left for a later report until
    // there is room to log them.
    [[nodiscard]] WriteReport take_report();

private:
    // What waits to be written to one log.
    struct WaitingText {
        // True when the log is emptied before text is written.
        bool start_over = false;
        std::string text;
    };
    using WaitingTexts = std::array<WaitingText, LOG_FILE_COUNT>;

    // Writes what is waiting until the writer is destroyed. Runs on the writing thread.
    void write_until_stopped();
    // Writes one batch to the destinations, emptying first those that start over.
    void write_batch(const WaitingTexts& batch);
    // The text waiting for all logs. Call with guard held.
    [[nodiscard]] std::size_t waiting_bytes() const;

    // Where each log's text goes, by LogFile.
    std::array<LogDestination*, LOG_FILE_COUNT> destinations;

    // Guards waiting, report and stopping.
    std::mutex guard;
    // Signalled when there is something to write, or when the writer stops.
    std::condition_variable work_available;
    // Signalled after each batch.
    std::condition_variable batch_written;
    // What is not yet taken by the writing thread, by LogFile.
    WaitingTexts waiting;
    WriteReport report;
    bool stopping = false;

    // How many requests were given and how many are done, equal when nothing is left to write.
    // Atomic, and changed only with guard held, so that a signal handler can compare them.
    std::atomic<std::uint32_t> requests_given { 0 };
    std::atomic<std::uint32_t> requests_done { 0 };

    // Declared last so it starts after the members it uses.
    std::thread writing_thread;
};

} // namespace log_writer

#endif /* LOG_WRITER_H */
