#include "rots/equipment_ratings/swing_speed.h"

#include "checked_multiply.h"
#include "rots/class_catalog/profession_coefficient.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace rots::equipment_ratings {
namespace {

    // The bulkiest weapon that dexterity still helps to swing.
    constexpr int MAX_BULK_FOR_DEXTERITY = 3;

    int clamp_to_int(std::int64_t value)
    {
        constexpr std::int64_t LOWEST = std::numeric_limits<int>::min();
        constexpr std::int64_t HIGHEST = std::numeric_limits<int>::max();
        return static_cast<int>(std::clamp(value, LOWEST, HIGHEST));
    }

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
    std::int64_t speed = weapon_swing_speed(weapon.strength, weapon.weight, weapon.bulk);
    if (weapon.two_handed) {
        speed *= 2;
    }

    if (weapon.bulk > MAX_BULK_FOR_DEXTERITY) {
        return clamp_to_int(speed);
    }

    // The lighter the weapon, the more dexterity counts.
    const std::int64_t dexterity_speed = weapon_swing_speed(weapon.dexterity, weapon.weight, weapon.bulk);
    const std::int64_t bulk = weapon.bulk;
    std::int64_t strength_part = 0;
    std::int64_t dexterity_part = 0;
    const bool strength_fits = checked_multiply(speed, bulk, strength_part);
    const bool dexterity_fits = checked_multiply(dexterity_speed, 5 - bulk, dexterity_part);
    // Fall back to the unblended speed if either weighted term overflows int64_t.
    if (strength_fits && dexterity_fits) {
        const std::int64_t blended_speed = (strength_part / 5) + (dexterity_part / 5);
        speed = std::max(speed, blended_speed);
    }

    return clamp_to_int(speed);
}

int swing_speed_limit(int dexterity, int attack_skill, int stealth_skill)
{
    const std::int64_t skill_total = static_cast<std::int64_t>(attack_skill) + (stealth_skill / 2);
    const std::int64_t limit = 3 * static_cast<std::int64_t>(dexterity) + (2 * skill_total / 3) + 100;
    return clamp_to_int(limit);
}

int swing_energy(int combined_speed)
{
    if (combined_speed <= 0) {
        return 0;
    }

    return class_catalog::doubled_square_root_coefficient(combined_speed / 100) / 20;
}

} // namespace rots::equipment_ratings
