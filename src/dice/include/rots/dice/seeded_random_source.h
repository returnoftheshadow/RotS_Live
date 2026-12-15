#pragma once

#include "rots/dice/random_source.h"
#include <random>

namespace rots::dice {

// An independent reproducible stream for scripted runs.
class SeededRandomSource final : public RandomSource {
public:
    // Initialize this stream without disturbing the server stream.
    explicit SeededRandomSource(unsigned int seed)
        : engine(seed)
    {
    }
    // Draw from the inclusive interval in either order.
    int next_int(int from, int to) override;
    // Consume one engine output per positive-sized die.
    int roll_dice(int count, int sides) override;

private:
    std::mt19937 engine; // State owned by this stream alone.
};

} // namespace rots::dice
