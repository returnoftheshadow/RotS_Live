#ifndef ROTS_EQUIPMENT_RATINGS_WEAPON_HIT_TYPE_H
#define ROTS_EQUIPMENT_RATINGS_WEAPON_HIT_TYPE_H

namespace rots::equipment_ratings {

// Attack type numbers of weapons, as the server's combat messages use them.
inline constexpr int HIT_PLAIN = 130;
inline constexpr int HIT_BLUDGEON = 131;
inline constexpr int HIT_PIERCE = 132;
inline constexpr int HIT_SLASH = 133;
inline constexpr int HIT_WHIP = 135;
inline constexpr int HIT_SPEAR = 136;
inline constexpr int HIT_CLEAVE = 140;
inline constexpr int HIT_FLAIL = 141;
inline constexpr int HIT_SMITE = 142;
inline constexpr int HIT_CRUSH = 143;

// Returns the HIT_ number of a weapon of this type; HIT_PLAIN for a number no weapon type uses.
[[nodiscard]] int weapon_hit_type(int weapon_type);

} // namespace rots::equipment_ratings

#endif
