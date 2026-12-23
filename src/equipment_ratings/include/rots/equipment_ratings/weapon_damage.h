#ifndef ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H
#define ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H

#include <optional>

namespace rots::equipment_ratings {

// The numbers that decide a weapon's damage.
struct WeaponStats {
    int offense = 0; // Offensive bonus.
    int parry = 0; // Parry bonus.
    int bulk = 0; // Bulk.
    int weapon_type = 0; // Server weapon type number.
    int level = 0; // Object level, after any reduction for its owner.
    int weight = 0; // Hundredths of a pound. Only bows and crossbows may weigh nothing.
};

// Returns the weapon's damage in tenths of a point, or nothing for a weapon that cannot be swung,
// or whose numbers are too extreme to work it out. Bulk below -3 or a negative weight can still
// give a damage.
[[nodiscard]] std::optional<int> weapon_damage_tenths(const WeaponStats& weapon);

} // namespace rots::equipment_ratings

#endif
