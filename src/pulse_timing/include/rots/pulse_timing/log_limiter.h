#ifndef ROTS_PULSE_TIMING_LOG_LIMITER_H
#define ROTS_PULSE_TIMING_LOG_LIMITER_H

#include <cstdint>
#include <optional>

namespace rots::pulse_timing {

// Rate-limits log emission to at most one entry per configured monotonic microsecond interval.
class LogLimiter {
public:
    // Creates a limiter requiring at least gap_us microseconds between allowed entries.
    explicit LogLimiter(std::int64_t gap_us);

    // Returns the count of suppressed entries since the last allowed entry when emission is
    // permitted at monotonic timestamp now_us, or std::nullopt when suppressed.
    [[nodiscard]] std::optional<std::uint32_t> allow(std::int64_t now_us);

private:
    // Minimum required spacing between allowed log entries, in microseconds.
    std::int64_t gap_us = 0;
    // Monotonic timestamp of the most recent allowed entry, in microseconds.
    std::int64_t last_allowed_us = 0;
    // True once allow() has permitted at least one entry.
    bool any_allowed = false;
    // Number of entries rejected since the last allowed entry.
    std::uint32_t skipped = 0;
};

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_LOG_LIMITER_H
