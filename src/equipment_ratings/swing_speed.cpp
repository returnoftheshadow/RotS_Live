#include "rots/equipment_ratings/swing_speed.h"

#include <cstdint>

namespace rots::equipment_ratings {

int weapon_swing_speed(int ability, int weight, int bulk)
{
    // Use 64-bit math because object shaping allows weights and bulks whose product overflows int.
    const std::int64_t resistance = static_cast<std::int64_t>(weight) * (static_cast<std::int64_t>(bulk) + 3);
    if (resistance == 0) {
        return 0;
    }
    return static_cast<int>(static_cast<std::int64_t>(ability) * 2500000 / resistance);
}

int combined_swing_speed(int swing_speed, int null_speed)
{
    if (swing_speed == 0 || null_speed == 0) {
        return 0;
    }

    // A negative swing_speed (such as from bulk < -3) can cancel out or flip the combined slowness.
    const int slowness = 1000000 / swing_speed + 1000000 / (null_speed * null_speed);
    return slowness > 0 ? 1000000 / slowness : 0;
}

} // namespace rots::equipment_ratings
