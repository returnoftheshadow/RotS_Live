#include "rots/pulse_timing/network_health.h"

#include <array>
#include <cstddef>
#include <gtest/gtest.h>
#include <vector>

using namespace rots::pulse_timing;

namespace {

// Builds count readings where the first slowed entries exceed their baseline by well over
// SLOWED_ABOVE_USUAL_MS.
std::vector<PlayerReading> readings_with_slowed(int count, int slowed)
{
    std::vector<PlayerReading> readings;
    readings.reserve(static_cast<std::size_t>(count));
    for (int player_index = 0; player_index < count; ++player_index) {
        int now_ms = 60;
        if (player_index < slowed) {
            now_ms = 310;
        }
        readings.push_back(PlayerReading { now_ms, 60, READINGS_TO_KNOW_USUAL + 1 });
    }
    return readings;
}

// Returns true when judge_network() and network_is_slow() blame the network for count players
// with slowed of them well above baseline.
bool is_slow(int count, int slowed)
{
    const std::vector<PlayerReading> readings = readings_with_slowed(count, slowed);
    const PerfNetwork network = judge_network(readings.data(), count);
    return network_is_slow(network);
}

} // namespace

TEST(NetworkHealth, NullOrNonPositiveCountReturnsEmptyAvailableSnapshot)
{
    const PerfNetwork null_result = judge_network(nullptr, 3);
    EXPECT_TRUE(null_result.available);
    EXPECT_EQ(null_result.playing, 0);
    EXPECT_EQ(null_result.slowed, 0);
    EXPECT_EQ(null_result.typical_ms, 0);
    EXPECT_EQ(null_result.worst_ms, 0);
    EXPECT_EQ(null_result.usual_ms, 0);

    const PlayerReading sample { 300, 60, 10 };
    const PerfNetwork zero_result = judge_network(&sample, 0);
    EXPECT_TRUE(zero_result.available);
    EXPECT_EQ(zero_result.playing, 0);
    EXPECT_EQ(zero_result.typical_ms, 0);

    const PerfNetwork negative_result = judge_network(&sample, -5);
    EXPECT_TRUE(negative_result.available);
    EXPECT_EQ(negative_result.playing, 0);
    EXPECT_EQ(negative_result.worst_ms, 0);
}

TEST(NetworkHealth, MedianHandlesSingleOddAndEvenUnsortedReadings)
{
    const PlayerReading single { 123, 45, 10 };
    const PerfNetwork single_result = judge_network(&single, 1);
    EXPECT_EQ(single_result.playing, 1);
    EXPECT_EQ(single_result.typical_ms, 123);
    EXPECT_EQ(single_result.worst_ms, 123);
    EXPECT_EQ(single_result.usual_ms, 45);

    const std::array<PlayerReading, 3> odd = { {
        { 900, 70, 20 },
        { 50, 50, 20 },
        { 310, 60, 20 },
    } };
    const int odd_count = static_cast<int>(odd.size());
    const PerfNetwork odd_result = judge_network(odd.data(), odd_count);
    EXPECT_EQ(odd_result.playing, 3);
    EXPECT_EQ(odd_result.slowed, 2);
    EXPECT_EQ(odd_result.typical_ms, 310);
    EXPECT_EQ(odd_result.worst_ms, 900);
    EXPECT_EQ(odd_result.usual_ms, 60);

    const std::array<PlayerReading, 4> even = { {
        { 400, 80, 10 },
        { 20, 40, 10 },
        { 200, 60, 10 },
        { 100, 50, 10 },
    } };
    const int even_count = static_cast<int>(even.size());
    const PerfNetwork even_result = judge_network(even.data(), even_count);
    EXPECT_EQ(even_result.playing, 4);
    EXPECT_EQ(even_result.typical_ms, 200) << "Expected upper-middle element at index count / 2.";
    EXPECT_EQ(even_result.usual_ms, 60) << "Expected upper-middle baseline at index count / 2.";
    EXPECT_EQ(even_result.worst_ms, 400);
}

TEST(NetworkHealth, SlowedThresholdStartsAtSlowedAboveUsualMs)
{
    const PlayerReading just_under { 60 + SLOWED_ABOVE_USUAL_MS - 1, 60, READINGS_TO_KNOW_USUAL };
    const PlayerReading at_mark { 60 + SLOWED_ABOVE_USUAL_MS, 60, READINGS_TO_KNOW_USUAL };

    EXPECT_EQ(judge_network(&just_under, 1).slowed, 0);
    EXPECT_EQ(judge_network(&at_mark, 1).slowed, 1);
}

TEST(NetworkHealth, BaselineIsTrustedAtReadingsToKnowUsual)
{
    const PlayerReading before_trust { 900, 60, READINGS_TO_KNOW_USUAL - 1 };
    const PlayerReading at_trust { 900, 60, READINGS_TO_KNOW_USUAL };

    EXPECT_EQ(judge_network(&before_trust, 1).slowed, 0);
    EXPECT_EQ(judge_network(&at_trust, 1).slowed, 1);
}

TEST(NetworkHealth, CapsEvaluationAtMaxNetworkReadings)
{
    constexpr int EXTRA_COUNT = 10;
    std::vector<PlayerReading> readings(
        static_cast<std::size_t>(MAX_NETWORK_READINGS + EXTRA_COUNT),
        PlayerReading { 50, 50, 10 });
    // Place an extreme reading past the cap so the snapshot proves it was ignored.
    readings[static_cast<std::size_t>(MAX_NETWORK_READINGS)] = PlayerReading { 9999, 50, 10 };

    const int reading_count = static_cast<int>(readings.size());
    const PerfNetwork network = judge_network(readings.data(), reading_count);
    EXPECT_EQ(network.playing, MAX_NETWORK_READINGS);
    EXPECT_EQ(network.worst_ms, 50);
    EXPECT_EQ(network.slowed, 0);
}

TEST(NetworkHealth, SlowJudgementRequiresMinimumSlowedPlayersAndHalf)
{
    EXPECT_TRUE(is_slow(14, 9));
    EXPECT_TRUE(is_slow(6, 3));
    EXPECT_TRUE(is_slow(LEAST_SLOWED_PLAYERS, LEAST_SLOWED_PLAYERS));
    EXPECT_FALSE(is_slow(LEAST_SLOWED_PLAYERS - 1, LEAST_SLOWED_PLAYERS - 1))
        << "Fewer than LEAST_SLOWED_PLAYERS must not blame the network.";
    EXPECT_FALSE(is_slow(7, 3)) << "Less than half of sampled players must not blame the network.";
    EXPECT_FALSE(is_slow(14, 1));
    EXPECT_FALSE(is_slow(0, 0));
}

TEST(NetworkHealth, UnavailableNetworkIsNeverSlow)
{
    PerfNetwork unavailable { };
    unavailable.available = false;
    unavailable.playing = 3;
    unavailable.slowed = 3;

    EXPECT_FALSE(network_is_slow(unavailable));
}
