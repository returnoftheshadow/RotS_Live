#include "program_end.h"

#include "rots/crash_report/crash_report.h"
#include "rots/crash_report/crash_watchdog.h"
#include "server_log.h"
#include "utils.h"

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <string>
#include <system_error>

namespace {

using crash_report::CrashWatchdog;

// How long a crashing server waits for a slow disk to take its last lines.
constexpr std::chrono::seconds CRASH_LOG_LIMIT(5);
// The restart script waits for the program to end. This leaves as much time for the report as for
// the log.
constexpr std::chrono::seconds CRASH_REPORT_LIMIT = 2 * CRASH_LOG_LIMIT;
// Far more time than saving takes, because ending the program while it writes a player's gear would
// cut the file short.
constexpr std::chrono::minutes CRASH_SAVE_LIMIT(5);

// Set from prepare_for_background_threads() until the program ends, so it also says whether the
// game may have started a second thread. A plain pointer, so that a signal handler can read it.
std::atomic<CrashWatchdog*> crash_watchdog(nullptr);
static_assert(std::atomic<CrashWatchdog*>::is_always_lock_free, "a signal handler needs a lock-free pointer");

// Arms the watchdog and flushes the log, then re-raises SIGABRT under the default handler.
void handle_abort(int)
{
    begin_crash(CrashWork::REPORT);
    std::signal(SIGABRT, SIG_DFL);
    std::raise(SIGABRT);
}

// For an exit that does not go through end_program(), such as the CREATE macro's when memory runs out.
void stop_log_at_exit()
{
    if (!stop_background_log()) {
        // atexit cannot read the original status (e.g., exit(0)); _Exit(EXIT_FAILURE) avoids hanging (see stop_background_log() for STOP_LIMIT).
        std::_Exit(EXIT_FAILURE);
    }
}

} // namespace

//============================================================================
bool prepare_for_background_threads()
{
    if (crash_watchdog != nullptr) {
        return true;
    }

    std::unique_ptr<CrashWatchdog> started;
    try {
        started = std::make_unique<CrashWatchdog>();
    } catch (const std::system_error& error) {
        const std::string message = std::string("SYSERR: the crash watchdog could not start: ") + error.what();
        log(message.c_str());
        return false;
    }

    crash_report::prepare();
    crash_watchdog = started.release();
    std::signal(SIGABRT, handle_abort);
    if (std::atexit(stop_log_at_exit) != 0) {
        log("SYSERR: the background log may lose its last lines when the server stops.");
    }
    return true;
}

//============================================================================
void end_program(int exit_status)
{
    end_program(exit_status, STOP_LIMIT);
}

//============================================================================
void end_program(int exit_status, std::chrono::milliseconds limit)
{
    if (!stop_background_log(limit)) {
        // std::exit() could wait for the disk, or for a lock the log's thread holds.
        std::_Exit(exit_status);
    }
    std::exit(exit_status);
}

//============================================================================
void begin_crash(CrashWork work)
{
    CrashWatchdog* const watchdog = crash_watchdog;
    if (watchdog != nullptr) {
        const std::chrono::milliseconds limit
            = work == CrashWork::SAVE_PLAYERS ? std::chrono::milliseconds(CRASH_SAVE_LIMIT) : CRASH_REPORT_LIMIT;
        watchdog->start_countdown(limit, EXIT_FAILURE);
    }
    finish_background_log_in_signal_handler(CRASH_LOG_LIMIT);
}

//============================================================================
void end_crashed_program(int exit_status)
{
    if (crash_watchdog != nullptr) {
        // exit() frees memory, which would wait for ever if the crash was inside malloc(): with a
        // second thread, malloc() takes a lock that this thread then still holds.
        std::_Exit(exit_status);
    }
    std::exit(exit_status);
}
