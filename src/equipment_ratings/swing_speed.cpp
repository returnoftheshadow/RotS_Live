#include "rots/equipment_ratings/swing_speed.h"

#include <algorithm>
#include <cmath>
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

    // Returns the unclamped raw swing speed, or 0 when weight is 0 or bulk is -3.
    // Uses 64-bit math because object shaping allows weights and bulks whose product overflows int.
    std::int64_t raw_weapon_swing_speed(int ability, int weight, int bulk)
    {
        const std::int64_t resistance = static_cast<std::int64_t>(weight) * (static_cast<std::int64_t>(bulk) + 3);
        if (resistance == 0) {
            return 0;
        }
        return static_cast<std::int64_t>(ability) * 2500000 / resistance;
    }

    // Returns 200 times the square root of value, rounded down. Precondition: value >= 0.
    int doubled_square_root_coefficient(int value)
    {
        const double root = std::sqrt(static_cast<double>(value));
        return static_cast<int>(root * 200.0);
    }

} // namespace

int weapon_swing_speed(int ability, int weight, int bulk)
{
    const std::int64_t raw_speed = raw_weapon_swing_speed(ability, weight, bulk);
    return clamp_to_int(raw_speed);
}

int combined_swing_speed(int swing_speed, int null_speed)
{
    if (swing_speed == 0 || null_speed == 0) {
        return 0;
    }

    const std::int64_t null_squared = static_cast<std::int64_t>(null_speed) * static_cast<std::int64_t>(null_speed);
    // A negative swing_speed (such as from bulk < -3) can cancel out or flip the combined slowness.
    const std::int64_t slowness = (1000000 / static_cast<std::int64_t>(swing_speed)) + (1000000 / null_squared);
    if (slowness <= 0) {
        return 0;
    }
    return static_cast<int>(1000000 / slowness);
}

int wielded_swing_speed(const WieldedWeapon& weapon)
{
    std::int64_t speed = raw_weapon_swing_speed(weapon.strength, weapon.weight, weapon.bulk);
    if (weapon.two_handed) {
        speed *= 2;
    }

    if (weapon.bulk > MAX_BULK_FOR_DEXTERITY) {
        return clamp_to_int(speed);
    }

    // The lighter the weapon, the more dexterity counts.
    const std::int64_t dexterity_speed = raw_weapon_swing_speed(weapon.dexterity, weapon.weight, weapon.bulk);
    const std::int64_t bulk = weapon.bulk;
    // For all 32-bit int inputs with bulk <= 3 and non-zero resistance, |speed * bulk| <= 4.3e16
    // and |dexterity_speed * (5 - bulk)| <= 4.8e16, well within int64_t.
    const std::int64_t blended_speed = (speed * bulk / 5) + (dexterity_speed * (5 - bulk) / 5);
    const std::int64_t effective_speed = std::max(speed, blended_speed);
    return clamp_to_int(effective_speed);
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

    return doubled_square_root_coefficient(combined_speed / 100) / 20;
}

} // namespace rots::equipment_ratings
