#ifndef CRASH_WATCHDOG_H
#define CRASH_WATCHDOG_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace crash_report {

// Ends a crashing program whose signal handler gets stuck, such as on a disk that does not answer.
// Standard C++ has no timer that a signal handler can start, so a thread that sleeps nearly all the
// time looks for a countdown.
class CrashWatchdog {
public:
    // Starts the thread. Throws std::system_error when it cannot.
    CrashWatchdog();
    // Stops the thread, and with it any countdown.
    ~CrashWatchdog();

    // A copy would share the thread.
    CrashWatchdog(const CrashWatchdog&) = delete;
    CrashWatchdog& operator=(const CrashWatchdog&) = delete;

    // Ends the program with exit_status about limit from now, unless it has ended by then. Safe in a
    // signal handler. Of several countdowns the one that ends first counts.
    void start_countdown(std::chrono::milliseconds limit, int exit_status);

private:
    void watch();

    // Guards stopping. A signal handler must not take it.
    std::mutex guard;
    std::condition_variable stop_requested;
    bool stopping = false;

    // What start_countdown() tells the thread: remaining looks and exit status, packed into one
    // atomic word so both update together (bit layout in pack_state() in crash_watchdog.cpp).
    std::atomic<std::uint64_t> countdown_state;

    // Declared last so it starts after the members it uses.
    std::thread watching_thread;
};

} // namespace crash_report

#endif /* CRASH_WATCHDOG_H */
