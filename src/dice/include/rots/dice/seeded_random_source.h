#ifndef ROTS_DICE_SEEDED_RANDOM_SOURCE_H
#define ROTS_DICE_SEEDED_RANDOM_SOURCE_H

#include "rots/dice/random_source.h"
#include <random>

namespace rots::dice {

// A random stream of its own: equal seeds give equal draws.
class SeededRandomSource final : public RandomSource {
public:
    // Starts the stream at seed.
    explicit SeededRandomSource(unsigned int seed)
        : engine(seed)
    {
    }
    int next_int(int from, int to) override;
    int roll_dice(int count, int sides) override;
    double unit() override;

private:
    std::mt19937 engine; // State owned by this stream alone.
};

} // namespace rots::dice

#endif
