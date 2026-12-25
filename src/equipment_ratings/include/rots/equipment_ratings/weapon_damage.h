#ifndef ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H
#define ROTS_EQUIPMENT_RATINGS_WEAPON_DAMAGE_H

#include <optional>

namespace rots::equipment_ratings {

// Attributes used to compute a weapon's base damage rating.
struct WeaponStats {
    int offense = 0; // Offensive bonus; reduces melee base damage and adds to bow/crossbow damage.
    int parry = 0; // Parry bonus; reduces melee base damage and is ignored for bows and crossbows.
    int bulk = 0; // Bulk rating; affects melee damage scaling and adds to bow/crossbow damage.
    int weapon_type = 0; // Weapon kind code from object value 3 (distinguishes melee kinds, bows, and crossbows).
    int level = 0; // Item level, after any reduction for its owner.
    int weight = 0; // Weight in hundredths of a pound; only bows and crossbows may weigh nothing.
};

// Returns the weapon's damage in tenths of a point, or std::nullopt if the weapon cannot be swung
// or the calculation overflows. Bulk below -3 or a negative weight can still yield a rating.
[[nodiscard]] std::optional<int> weapon_damage_tenths(const WeaponStats& weapon);

} // namespace rots::equipment_ratings

#endif
