#include "rots/log_writer/log_writer.h"

#include <algorithm>
#include <utility>

namespace log_writer {
namespace {

    // How often a signal handler checks whether the writing is done.
    constexpr std::chrono::milliseconds SIGNAL_HANDLER_POLL_INTERVAL(5);

    // True on a LogWriter's own thread.
    thread_local bool is_writing_thread = false;

    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
        "a signal handler needs lock-free request counts");

} // namespace

//============================================================================
LogWriter::LogWriter(LogDestination& server_log, LogDestination& last_commands)
    : destinations { &server_log, &last_commands }
    , writing_thread(&LogWriter::write_until_stopped, this)
{
}

//============================================================================
LogWriter::~LogWriter()
{
    {
        const std::scoped_lock lock(guard);
        stopping = true;
    }
    work_available.notify_one();
    writing_thread.join();
}

//============================================================================
void LogWriter::write(LogFile file, std::string_view line)
{
    {
        const std::scoped_lock lock(guard);
        if (waiting_bytes() + line.size() > MAX_WAITING_BYTES) {
            ++report.lost_lines;
            return;
        }

        waiting[static_cast<std::size_t>(file)].text.append(line);
        ++requests_given;
    }
    work_available.notify_one();
}

//============================================================================
void LogWriter::start_over(LogFile file)
{
    {
        const std::scoped_lock lock(guard);
        WaitingText& log = waiting[static_cast<std::size_t>(file)];
        log.start_over = true;
        log.text.clear();
        ++requests_given;
    }
    work_available.notify_one();
}

//============================================================================
bool LogWriter::finish(std::chrono::milliseconds limit)
{
    std::unique_lock<std::mutex> lock(guard);
    const std::uint32_t last_request = requests_given;
    // The counts wrap round, so they are compared by their distance.
    return batch_written.wait_for(lock, limit, [&]() -> bool {
        return static_cast<std::int32_t>(requests_done - last_request) >= 0;
    });
}

//============================================================================
void LogWriter::wait_in_signal_handler(std::chrono::milliseconds limit) const
{
    if (is_writing_thread) {
        return;
    }

    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + limit;
    while (requests_done != requests_given && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(SIGNAL_HANDLER_POLL_INTERVAL);
    }
}

//============================================================================
WriteReport LogWriter::take_report()
{
    const std::scoped_lock lock(guard);
    WriteReport taken = std::exchange(report, WriteReport { });
    // A line about the loss would be lost as well while the queue is still nearly full.
    if (waiting_bytes() > MAX_WAITING_BYTES / 2) {
        report.lost_lines = std::exchange(taken.lost_lines, 0);
    }
    return taken;
}

//============================================================================
void LogWriter::write_until_stopped()
{
    is_writing_thread = true;
    std::unique_lock<std::mutex> lock(guard);
    while (true) {
        work_available.wait(lock, [this]() -> bool { return stopping || requests_done != requests_given; });
        if (requests_done == requests_given) {
            return;
        }

        const WaitingTexts batch = std::exchange(waiting, WaitingTexts { });
        const std::uint32_t batch_end = requests_given;
        lock.unlock();

        const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        write_batch(batch);
        const std::chrono::microseconds took
            = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started);

        lock.lock();
        report.total_time += took;
        report.longest_write = std::max(report.longest_write, took);
        requests_done = batch_end;
        batch_written.notify_all();
    }
}

//============================================================================
void LogWriter::write_batch(const WaitingTexts& batch)
{
    for (std::size_t file_index = 0; file_index < LOG_FILE_COUNT; ++file_index) {
        const WaitingText& log = batch[file_index];
        LogDestination& destination = *destinations[file_index];
        if (log.start_over) {
            destination.start_over();
        }
        if (!log.text.empty()) {
            destination.write(log.text);
        }
    }
}

//============================================================================
std::size_t LogWriter::waiting_bytes() const
{
    std::size_t total = 0;
    for (const WaitingText& log : waiting) {
        total += log.text.size();
    }
    return total;
}

} // namespace log_writer
