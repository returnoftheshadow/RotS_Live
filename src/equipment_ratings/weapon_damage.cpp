#include "rots/equipment_ratings/weapon_damage.h"

#include "checked_multiply.h"
#include "rots/class_catalog/profession_coefficient.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace rots::equipment_ratings {

namespace {

    // Server weapon type numbers the rule treats differently.
    constexpr int WHIPPING = 2;
    constexpr int SLASHING = 3;
    constexpr int SLASHING_TWO_HANDED = 4;
    constexpr int BLUDGEONING = 6;
    constexpr int BLUDGEONING_TWO_HANDED = 7;
    constexpr int BOW = 13;
    constexpr int CROSSBOW = 14;

    // The wielder every weapon is rated for: both hands, 20 strength and 20 dexterity.
    constexpr std::int64_t RATED_STRENGTH = 2 * 20;
    constexpr std::int64_t RATED_SPEED_LIMIT = 225;

    // Type-adjusted combat bonuses used when weighting a weapon's damage.
    struct Bonuses {
        std::int64_t offense = 0; // Offensive bonus after weapon-type adjustment.
        std::int64_t parry = 0; // Parry bonus after weapon-type adjustment.
    };

    // Applies weapon-type-specific adjustments to the weapon's offensive and parry bonuses.
    Bonuses adjust_for_type(const WeaponStats& weapon)
    {
        Bonuses bonuses { weapon.offense, weapon.parry };
        switch (weapon.weapon_type) {
        case WHIPPING:
            bonuses.parry += 8;
            bonuses.offense -= 5;
            break;
        case SLASHING:
        case SLASHING_TWO_HANDED:
            bonuses.parry -= 2;
            break;
        case BLUDGEONING:
        case BLUDGEONING_TWO_HANDED:
            bonuses.parry += 3;
            break;
        default:
            break;
        }
        return bonuses;
    }

    // Returns how much of the parry bonus counts against damage.
    std::int64_t weigh_parry(std::int64_t parry)
    {
        if (parry < -7) {
            return parry / 3 - 1;
        }

        if (parry < 0) {
            return parry / 2;
        }

        if (parry > 5) {
            return parry * 2 - 5;
        }
        return parry;
    }

    // Returns how much of the offensive bonus counts against damage.
    std::int64_t weigh_offense(std::int64_t offense)
    {
        if (offense < -7) {
            return offense / 2 - 1;
        }

        if (offense < 0) {
            return offense * 2 / 3;
        }
        return std::min<std::int64_t>(offense, 40);
    }

    // Returns the energy a rated wielder regains, about 100 on average, or 0 when the weapon cannot
    // be swung.
    int swing_energy(const WeaponStats& weapon)
    {
        const std::int64_t resistance
            = static_cast<std::int64_t>(weapon.weight) * (static_cast<std::int64_t>(weapon.bulk) + 3);
        if (resistance == 0) {
            return 0;
        }

        const std::int64_t swing_speed = RATED_STRENGTH * 2500000 / resistance;
        if (swing_speed == 0) {
            return 0;
        }

        // A negative swing speed can cancel the limit's term or outweigh it.
        const std::int64_t slowness
            = 1000000 / swing_speed + 1000000 / (RATED_SPEED_LIMIT * RATED_SPEED_LIMIT);
        if (slowness <= 0) {
            return 0;
        }
        const int speed = static_cast<int>(1000000 / slowness);
        return class_catalog::doubled_square_root_coefficient(speed / 100) / 20;
    }

    // Returns damage with only three quarters of what exceeds limit.
    std::int64_t soften_above(std::int64_t damage, std::int64_t limit)
    {
        if (damage <= limit) {
            return damage;
        }
        // Whole groups of four first, so the product cannot overflow.
        const std::int64_t excess = damage - limit;
        return limit + excess / 4 * 3 + excess % 4 * 3 / 4;
    }

    // Converts value to int, or returns std::nullopt if it falls outside int's range.
    std::optional<int> fit_into_int(std::int64_t value)
    {
        if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
            return std::nullopt;
        }
        return static_cast<int>(value);
    }

} // namespace

std::optional<int> weapon_damage_tenths(const WeaponStats& weapon)
{
    if (weapon.weapon_type == BOW || weapon.weapon_type == CROSSBOW) {
        return fit_into_int(static_cast<std::int64_t>(weapon.level / 3) + weapon.offense + weapon.bulk);
    }

    const int energy = swing_energy(weapon);
    if (energy == 0) {
        return std::nullopt;
    }

    const Bonuses bonuses = adjust_for_type(weapon);
    const std::int64_t weighed_parry = weigh_parry(bonuses.parry);
    const std::int64_t from_parry = 40 + static_cast<std::int64_t>(weapon.level) - weighed_parry;
    const std::int64_t weighed_offense = weigh_offense(bonuses.offense);
    const std::int64_t from_offense = 50 - weighed_offense;
    const std::int64_t bulk = weapon.bulk;
    std::int64_t bulk_distance = 0;
    if (bulk >= 3) {
        bulk_distance = bulk - 3;
    } else {
        bulk_distance = 3 - bulk;
    }
    const std::int64_t from_bulk = 20 - bulk_distance;

    std::int64_t damage = 0;
    if (!checked_multiply(from_parry, from_offense, damage)) {
        return std::nullopt;
    }

    if (!checked_multiply(damage, 4, damage)) {
        return std::nullopt;
    }

    if (!checked_multiply(damage / 3, from_bulk, damage)) {
        return std::nullopt;
    }

    if (!checked_multiply(damage / 20 / energy, 3, damage)) {
        return std::nullopt;
    }

    const std::int64_t first_softened = soften_above(damage, 70);
    const std::int64_t softened = soften_above(first_softened, 90);
    return fit_into_int(softened);
}

} // namespace rots::equipment_ratings
