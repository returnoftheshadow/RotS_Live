#ifndef ROTS_EQUIPMENT_RATINGS_SWING_SPEED_H
#define ROTS_EQUIPMENT_RATINGS_SWING_SPEED_H

namespace rots::equipment_ratings {

// Returns a weapon's raw swing speed for a character stat (strength or dexterity), weapon
// weight (in 1/100 lb), and bulk, or 0 if those inputs produce no swing speed.
[[nodiscard]] int weapon_swing_speed(int ability, int weight, int bulk);

// Combines a weapon's swing speed with the wielder's base speed cap (null_speed) into the
// squared speed used for attack speed. Returns 0 if either input is 0 or the two have no
// positive combination, meaning the weapon cannot be swung.
[[nodiscard]] int combined_swing_speed(int swing_speed, int null_speed);

} // namespace rots::equipment_ratings

#endif
