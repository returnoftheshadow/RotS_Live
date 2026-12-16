#ifndef ROTS_DICE_STDLIB_RANDOM_SOURCE_H
#define ROTS_DICE_STDLIB_RANDOM_SOURCE_H

#include "rots/dice/random_source.h"
#include <optional>

namespace rots::dice {

// Preserves the process-wide std::rand stream used by existing game code.
class StdlibRandomSource final : public RandomSource {
public:
    int next_int(int from, int to) override;
    int roll_dice(int count, int sides) override;
    // Returns one draw divided by RAND_MAX, from 0 to 1 inclusive.
    double unit();
    // Returns the smaller endpoint plus unit() times the larger one, so results lie between the
    // smaller endpoint and the sum of both. Consumes one draw.
    double offset(double from, double to);
};

// Seeds the shared std::rand stream and returns the seed used: requested_seed when present,
// otherwise the result of draw_fresh_seed.
[[nodiscard]] unsigned int seed_random_numbers(
    std::optional<unsigned int> requested_seed, unsigned int (&draw_fresh_seed)());

} // namespace rots::dice

#endif
