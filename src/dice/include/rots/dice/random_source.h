#pragma once

namespace rots::dice {

// Supplies inclusive integer draws for game rules.
class RandomSource {
public:
    virtual ~RandomSource() = default;
    // Reversed endpoints are accepted. A constant interval consumes no draws.
    virtual int next_int(int from, int to) = 0;
    // Sum independent one-based rolls. Nonpositive counts or sizes return zero.
    virtual int roll_dice(int count, int sides) = 0;
};

} // namespace rots::dice
