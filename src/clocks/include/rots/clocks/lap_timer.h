#ifndef ROTS_CLOCKS_LAP_TIMER_H
#define ROTS_CLOCKS_LAP_TIMER_H

#include "rots/clocks/clock.h"

// Measures the real time that passes between successive readings, on a monotonic clock that
// changes to the system time do not affect.
class LapTimer {
public:
    // Starts timing from the moment of construction.
    LapTimer();
    // Measure against a borrowed monotonic source that outlives the timer.
    explicit LapTimer(const rots::clocks::Clock& clock);

    // Prevents binding to a temporary Clock that would dangle.
    LapTimer(const rots::clocks::Clock&&) = delete;

    // Returns the seconds since the previous call, or since construction on the first call.
    // Never negative.
    float get_elapsed_seconds();

private:
    const rots::clocks::Clock* source = nullptr; // Null selects the system steady clock.
    // When the last reading was taken: construction, then each get_elapsed_seconds() call.
    std::chrono::steady_clock::time_point last_reading;
};

#endif // ROTS_CLOCKS_LAP_TIMER_H
