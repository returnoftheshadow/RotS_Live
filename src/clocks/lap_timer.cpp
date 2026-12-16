/* lap_timer.cpp */

#include "rots/clocks/lap_timer.h"

//============================================================================
LapTimer::LapTimer()
    : last_reading(std::chrono::steady_clock::now())
{
}

//============================================================================
LapTimer::LapTimer(const rots::clocks::Clock& clock)
    : source(&clock)
    , last_reading(clock.steady_now())
{
}

//============================================================================
float LapTimer::get_elapsed_seconds()
{
    std::chrono::steady_clock::time_point now;
    if (source != nullptr) {
        now = source->steady_now();
    } else {
        now = std::chrono::steady_clock::now();
    }

    const std::chrono::duration<float> elapsed = now - last_reading;
    last_reading = now;
    return elapsed.count();
}
