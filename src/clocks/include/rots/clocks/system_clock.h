#ifndef ROTS_CLOCKS_SYSTEM_CLOCK_H
#define ROTS_CLOCKS_SYSTEM_CLOCK_H

#include "rots/clocks/clock.h"

namespace rots::clocks {

// Reads wall and elapsed time from the host.
class SystemClock final : public Clock {
public:
    std::int64_t now_epoch_seconds() const override;
    std::chrono::steady_clock::time_point steady_now() const override;
};

} // namespace rots::clocks

#endif
