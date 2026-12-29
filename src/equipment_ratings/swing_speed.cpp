#include "rots/equipment_ratings/swing_speed.h"

#include "rots/class_catalog/profession_coefficient.h"

#include <algorithm>
#include <cstdint>

namespace rots::equipment_ratings {
namespace {

    // The bulkiest weapon that dexterity still helps to swing.
    constexpr int MAX_BULK_FOR_DEXTERITY = 3;

} // namespace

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

int wielded_swing_speed(const WieldedWeapon& weapon)
{
    int speed = weapon_swing_speed(weapon.strength, weapon.weight, weapon.bulk);
    if (weapon.two_handed) {
        speed *= 2;
    }
    if (weapon.bulk > MAX_BULK_FOR_DEXTERITY) {
        return speed;
    }

    // The lighter the weapon, the more dexterity counts.
    const int dexterity_speed = weapon_swing_speed(weapon.dexterity, weapon.weight, weapon.bulk);
    const int blended_speed = (speed * weapon.bulk / 5) + (dexterity_speed * (5 - weapon.bulk) / 5);
    return std::max(speed, blended_speed);
}

int swing_speed_limit(int dexterity, int attack_skill, int stealth_skill)
{
    return 3 * dexterity + 2 * (attack_skill + stealth_skill / 2) / 3 + 100;
}

int swing_energy(int combined_speed)
{
    return class_catalog::doubled_square_root_coefficient(combined_speed / 100) / 20;
}

} // namespace rots::equipment_ratings
