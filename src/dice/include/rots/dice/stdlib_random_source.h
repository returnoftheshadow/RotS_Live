#pragma once

#include "rots/dice/random_source.h"
#include <optional>

namespace rots::dice {

// Preserves the process-wide std::rand stream used by existing game code.
class StdlibRandomSource final : public RandomSource {
public:
    // Consume one draw unless both endpoints are equal.
    int next_int(int from, int to) override;
    // Consume a draw even for a one-sided die.
    int roll_dice(int count, int sides) override;
    // Return one draw divided by RAND_MAX, including both endpoints.
    double unit();
    // Preserve the historical lower endpoint plus a draw scaled by the upper endpoint.
    double offset(double from, double to);
};

// Seed the shared stream, consulting draw_fresh_seed only when requested_seed is absent.
[[nodiscard]] unsigned int seed_random_numbers(std::optional<unsigned int> requested_seed, unsigned int (&draw_fresh_seed)());

} // namespace rots::dice
