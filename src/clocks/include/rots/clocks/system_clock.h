#pragma once

#include "rots/clocks/clock.h"

namespace rots::clocks {

// Reads wall and elapsed time from the host.
class SystemClock final : public Clock {
public:
    // Current Unix timestamp in whole seconds.
    std::int64_t now_epoch_seconds() const override;
    // Current host monotonic instant.
    std::chrono::steady_clock::time_point steady_now() const override;
};

} // namespace rots::clocks
