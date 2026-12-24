#include "rots/clocks/system_clock.h"
#include <limits>

namespace rots::clocks {
std::int64_t SystemClock::now_epoch_seconds() const
{
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    const std::chrono::system_clock::duration elapsed = now.time_since_epoch();
    const std::chrono::seconds elapsed_seconds
        = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
    return elapsed_seconds.count();
}

std::chrono::steady_clock::time_point SystemClock::steady_now() const
{
    return std::chrono::steady_clock::now();
}

unsigned int draw_clock_seed()
{
    // Folding the high half into the low half keeps both the fast-changing nanoseconds and the
    // date in the 32 bits std::srand takes.
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    const std::chrono::system_clock::duration since_epoch = now.time_since_epoch();
    const std::chrono::nanoseconds nanoseconds_since_epoch
        = std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch);
    const std::chrono::nanoseconds::rep raw_nanoseconds = nanoseconds_since_epoch.count();
    const auto nanoseconds = static_cast<std::uint64_t>(raw_nanoseconds);
    static_assert(std::numeric_limits<unsigned int>::digits >= 32, "the folded seed must fit");
    return static_cast<std::uint32_t>(nanoseconds ^ (nanoseconds >> 32));
}

} // namespace rots::clocks
