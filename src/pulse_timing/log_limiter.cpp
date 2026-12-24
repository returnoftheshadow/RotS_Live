#include "rots/pulse_timing/log_limiter.h"

namespace rots::pulse_timing {

LogLimiter::LogLimiter(std::int64_t gap_us)
    : gap_us(gap_us)
{
}

std::optional<std::uint32_t> LogLimiter::allow(std::int64_t now_us)
{
    if (any_allowed && now_us - last_allowed_us < gap_us) {
        ++skipped;
        return std::nullopt;
    }

    const std::uint32_t suppressed_before = skipped;
    skipped = 0;
    any_allowed = true;
    last_allowed_us = now_us;
    return suppressed_before;
}

} // namespace rots::pulse_timing
