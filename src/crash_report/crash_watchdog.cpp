#include "crash_watchdog.h"

#include <cstdlib>

namespace crash_report {
namespace {

    constexpr std::chrono::milliseconds LOOK_INTERVAL(250);
    constexpr int NO_COUNTDOWN = -1;

    static_assert(std::atomic<int>::is_always_lock_free, "a signal handler needs a lock-free int");

} // namespace

//============================================================================
CrashWatchdog::CrashWatchdog()
    : looks_left(NO_COUNTDOWN)
    , watching_thread(&CrashWatchdog::watch, this)
{
}

//============================================================================
CrashWatchdog::~CrashWatchdog()
{
    {
        const std::scoped_lock lock(guard);
        stopping = true;
    }
    stop_requested.notify_one();
    watching_thread.join();
}

//============================================================================
void CrashWatchdog::start_countdown(std::chrono::milliseconds limit, int exit_status)
{
    if (looks_left != NO_COUNTDOWN) {
        return;
    }
    status = exit_status;
    looks_left = static_cast<int>(limit / LOOK_INTERVAL);
}

//============================================================================
void CrashWatchdog::watch()
{
    std::unique_lock<std::mutex> lock(guard);
    while (!stop_requested.wait_for(lock, LOOK_INTERVAL, [this]() -> bool { return stopping; })) {
        if (looks_left == NO_COUNTDOWN) {
            continue;
        }
        if (looks_left == 0) {
            // Not std::exit(): the stuck thread may hold what the exit would wait for.
            std::_Exit(status);
        }
        --looks_left;
    }
}

} // namespace crash_report
