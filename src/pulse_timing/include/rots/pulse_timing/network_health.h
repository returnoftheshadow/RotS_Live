#ifndef ROTS_PULSE_TIMING_NETWORK_HEALTH_H
#define ROTS_PULSE_TIMING_NETWORK_HEALTH_H

#include "rots/pulse_timing/perf_text.h"

namespace rots::pulse_timing {

// Network latency classification derived from per-player round-trip readings.

// Milliseconds above a player's usual round trip that marks that player as slowed.
inline constexpr int SLOWED_ABOVE_USUAL_MS = 100;
// Readings required before a player's usual round trip is trusted for slowdown detection.
inline constexpr int READINGS_TO_KNOW_USUAL = 5;
// Minimum number of slowed players required before blaming the network.
inline constexpr int LEAST_SLOWED_PLAYERS = 3;
// Maximum number of player readings evaluated in a single network judgement.
inline constexpr int MAX_NETWORK_READINGS = 256;

// One player's connection round-trip reading and baseline history.
struct PlayerReading {
    // Most recent round-trip time for this player, in milliseconds.
    int now_ms = 0;
    // Baseline round-trip time before this reading, in milliseconds.
    int usual_ms = 0;
    // Number of prior readings contributing to usual_ms.
    int readings = 0;
};

// Summarizes up to MAX_NETWORK_READINGS entries from readings (or zero players when readings is
// null or count <= 0) into an available PerfNetwork snapshot.
[[nodiscard]] PerfNetwork judge_network(const PlayerReading* readings, int count);

// Returns true when network is available and enough players are slowed together to blame the
// network.
[[nodiscard]] bool network_is_slow(const PerfNetwork& network);

} // namespace rots::pulse_timing

#endif // ROTS_PULSE_TIMING_NETWORK_HEALTH_H
