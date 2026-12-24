#ifndef ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H
#define ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H

#include <optional>

namespace rots::equipment_ratings {

// Attributes used to compute a weapon's base damage rating.
struct WeaponStats {
    int offense = 0; // Combat offensive bonus; higher values trade off against base damage.
    int parry = 0; // Combat parry bonus; higher values trade off against base damage.
    int bulk = 0; // Size and clumsiness rating affecting swing speed and damage scaling.
    int weapon_type = 0; // Weapon kind code from object value 3 (distinguishes melee kinds, bows, and crossbows).
    int level = 0; // Item level, after any reduction for its owner.
    int weight = 0; // Weight in hundredths of a pound; only bows and crossbows may weigh nothing.
};

// Returns the weapon's damage in tenths of a point, or std::nullopt if the weapon cannot be swung
// or the calculation overflows. Bulk below -3 or a negative weight can still yield a rating.
[[nodiscard]] std::optional<int> weapon_damage_tenths(const WeaponStats& weapon);

} // namespace rots::equipment_ratings

#endif
