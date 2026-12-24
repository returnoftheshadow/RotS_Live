#ifndef ROTS_CLOCKS_CRASHSAVE_SCHEDULE_H
#define ROTS_CLOCKS_CRASHSAVE_SCHEDULE_H

// Converts a configured crash-save interval (seconds) into game-loop pulses, clamping the
// interval to at least 15 seconds and tics_per_second to at least 1.
int autosave_interval_pulses(int interval_seconds, int tics_per_second);

// Per-pulse accumulator for periodic crash-save scheduling.
struct AutosaveTimer {
    // Pulses counted since the timer last fired; reset to 0 each time tick() fires.
    int pulses_since_fire = 0;

    // Advances by one pulse. Returns true and resets when interval_pulses have elapsed; clamps
    // non-positive intervals to 1.
    bool tick(int interval_pulses);
};

#endif // ROTS_CLOCKS_CRASHSAVE_SCHEDULE_H
