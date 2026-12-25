#include "rots/character_creation/experience.h"

#include <limits>

namespace rots::character_creation {

namespace {

    constexpr int EXPERIENCE_FACTOR = 1500;
    constexpr int HIGHEST_EXACT_LEVEL = 1196; // 1196 * 1196 * 1500 is 2,145,624,000.

} // namespace

// Uses 1500 * level^2; magnitudes past HIGHEST_EXACT_LEVEL overflow 32-bit signed int.
int xp_to_level(int level)
{
    if (level < -HIGHEST_EXACT_LEVEL || level > HIGHEST_EXACT_LEVEL) {
        return std::numeric_limits<int>::max();
    }
    return level * level * EXPERIENCE_FACTOR;
}

} // namespace rots::character_creation
