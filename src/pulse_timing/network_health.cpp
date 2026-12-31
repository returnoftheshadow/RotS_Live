#include "rots/pulse_timing/network_health.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace rots::pulse_timing {

namespace {

    // Returns the upper-middle element after sorting values[0..count), or 0 when count <= 0.
    int middle_of(int* values, int count)
    {
        if (count <= 0) {
            return 0;
        }

        std::sort(values, values + count);
        return values[count / 2];
    }

} // namespace

//============================================================================
PerfNetwork judge_network(const PlayerReading* readings, int count)
{
    PerfNetwork network { };
    network.available = true;
    if (readings == nullptr) {
        return network;
    }

    std::array<int, MAX_NETWORK_READINGS> now { };
    std::array<int, MAX_NETWORK_READINGS> usual { };
    const int players = std::clamp(count, 0, MAX_NETWORK_READINGS);
    for (int player_index = 0; player_index < players; ++player_index) {
        const std::size_t slot = static_cast<std::size_t>(player_index);
        const PlayerReading& reading = readings[player_index];
        now[slot] = reading.now_ms;
        usual[slot] = reading.usual_ms;
        network.worst_ms = std::max(network.worst_ms, reading.now_ms);
        const bool knows_usual = reading.readings >= READINGS_TO_KNOW_USUAL;
        const bool above_threshold = (reading.now_ms - reading.usual_ms) >= SLOWED_ABOVE_USUAL_MS;
        if (knows_usual && above_threshold) {
            ++network.slowed;
        }
    }

    network.playing = players;
    network.typical_ms = middle_of(now.data(), players);
    network.usual_ms = middle_of(usual.data(), players);
    return network;
}

//============================================================================
bool network_is_slow(const PerfNetwork& network)
{
    const bool enough_players = network.slowed >= LEAST_SLOWED_PLAYERS;
    const bool at_least_half = network.slowed * 2 >= network.playing;
    return network.available && enough_players && at_least_half;
}

} // namespace rots::pulse_timing
