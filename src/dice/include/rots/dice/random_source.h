#ifndef ROTS_DICE_RANDOM_SOURCE_H
#define ROTS_DICE_RANDOM_SOURCE_H

namespace rots::dice {

// Supplies the random draws for game rules.
class RandomSource {
public:
    virtual ~RandomSource() = default;
    // Returns a value in the inclusive interval between from and to, given in either order. Equal
    // endpoints consume no draw; any other interval consumes one.
    virtual int next_int(int from, int to) = 0;
    // Returns the sum of count independent rolls of 1 to sides, consuming one draw per die,
    // one-sided dice included. Returns 0 without drawing when count or sides is below one.
    virtual int roll_dice(int count, int sides) = 0;
    // Returns a value from 0 to 1 inclusive, consuming one draw.
    virtual double unit() = 0;
};

} // namespace rots::dice

#endif
