#ifndef ROTS_CLOCKS_CLOCK_H
#define ROTS_CLOCKS_CLOCK_H

#include <chrono>
#include <cstdint>

namespace rots::clocks {

// Supplies independent wall and monotonic readings to periodic work.
class Clock {
public:
    virtual ~Clock() = default;
    // Unix time for absolute deadlines.
    virtual std::int64_t now_epoch_seconds() const = 0;
    // Nondecreasing instants for measuring elapsed time.
    virtual std::chrono::steady_clock::time_point steady_now() const = 0;
};

// Returns a seed for std::srand taken from the current system time.
[[nodiscard]] unsigned int draw_clock_seed();

} // namespace rots::clocks

#endif
