#include "rots/crash_report/crash_watchdog.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace crash_report {
namespace {

    constexpr std::chrono::milliseconds LOOK_INTERVAL(250);
    constexpr std::uint32_t NO_COUNTDOWN_LOOKS = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint32_t MAX_COUNTDOWN_LOOKS = NO_COUNTDOWN_LOOKS - 1;
    constexpr int DEFAULT_EXIT_STATUS = 1;
    constexpr int STATUS_BITS = 32;

    static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "a signal handler needs a lock-free 64-bit integer");
    static_assert(sizeof(int) <= sizeof(std::uint32_t), "exit status must fit in 32 bits");

    // Packs remaining look count into the upper 32 bits and exit status into the lower 32 bits.
    constexpr std::uint64_t pack_state(std::uint32_t looks, int exit_status)
    {
        const std::uint32_t status_bits = static_cast<std::uint32_t>(exit_status);
        return (static_cast<std::uint64_t>(looks) << STATUS_BITS) | static_cast<std::uint64_t>(status_bits);
    }

    constexpr std::uint32_t unpack_looks(std::uint64_t state)
    {
        return static_cast<std::uint32_t>(state >> STATUS_BITS);
    }

    constexpr int unpack_status(std::uint64_t state)
    {
        const std::uint32_t status_bits = static_cast<std::uint32_t>(state);
        return static_cast<int>(status_bits);
    }

    // Clamps limit into [0, MAX_COUNTDOWN_LOOKS] looks so negative or huge durations cannot wrap
    // or collide with NO_COUNTDOWN_LOOKS.
    constexpr std::uint32_t looks_for_limit(std::chrono::milliseconds limit)
    {
        if (limit <= std::chrono::milliseconds::zero()) {
            return 0;
        }
        const std::chrono::milliseconds::rep raw_looks = limit / LOOK_INTERVAL;
        const std::chrono::milliseconds::rep max_looks = static_cast<std::chrono::milliseconds::rep>(MAX_COUNTDOWN_LOOKS);
        return static_cast<std::uint32_t>(std::min(raw_looks, max_looks));
    }

    // Returns true when no countdown is active or new_looks ends sooner than current_state.
    constexpr bool is_shorter_countdown(std::uint64_t current_state, std::uint32_t new_looks)
    {
        const std::uint32_t current_looks = unpack_looks(current_state);
        return current_looks == NO_COUNTDOWN_LOOKS || new_looks < current_looks;
    }

} // namespace

//============================================================================
CrashWatchdog::CrashWatchdog()
    : countdown_state(pack_state(NO_COUNTDOWN_LOOKS, DEFAULT_EXIT_STATUS))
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
    const std::uint32_t new_looks = looks_for_limit(limit);
    const std::uint64_t desired_state = pack_state(new_looks, exit_status);
    std::uint64_t current_state = countdown_state.load(std::memory_order_acquire);
    while (is_shorter_countdown(current_state, new_looks)) {
        if (countdown_state.compare_exchange_weak(
                current_state, desired_state, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return;
        }
    }
}

//============================================================================
void CrashWatchdog::watch()
{
    std::unique_lock<std::mutex> lock(guard);
    while (!stop_requested.wait_for(lock, LOOK_INTERVAL, [this]() -> bool { return stopping; })) {
        std::uint64_t current_state = countdown_state.load(std::memory_order_acquire);
        while (unpack_looks(current_state) != NO_COUNTDOWN_LOOKS) {
            const std::uint32_t current_looks = unpack_looks(current_state);
            const int current_status = unpack_status(current_state);
            if (current_looks == 0) {
                // Not std::exit(): the stuck thread may hold what the exit would wait for.
                std::_Exit(current_status);
            }
            const std::uint64_t next_state = pack_state(current_looks - 1, current_status);
            if (countdown_state.compare_exchange_weak(
                    current_state, next_state, std::memory_order_acq_rel, std::memory_order_acquire)) {
                break;
            }
        }
    }
}

} // namespace crash_report
