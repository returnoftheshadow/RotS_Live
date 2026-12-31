#ifndef ROTS_EQUIPMENT_RATINGS_SWING_SPEED_H
#define ROTS_EQUIPMENT_RATINGS_SWING_SPEED_H

namespace rots::equipment_ratings {

// Returns a weapon's raw swing speed for a character stat (strength or dexterity), weapon
// weight (in 1/100 lb), and bulk, clamped to the int range, or 0 if those inputs produce no
// swing speed.
[[nodiscard]] int weapon_swing_speed(int ability, int weight, int bulk);

// Combines a weapon's swing speed with the wielder's base speed cap (null_speed) into the
// squared speed used for attack speed. Returns 0 if either input is 0 or the two have no
// positive combination, meaning the weapon cannot be swung.
[[nodiscard]] int combined_swing_speed(int swing_speed, int null_speed);

// A weapon in somebody's hands.
struct WieldedWeapon {
    int strength = 0;
    int dexterity = 0;
    int weight = 0; // In 1/100 lb.
    int bulk = 0;
    bool two_handed = false;
};

// Returns the raw swing speed of a weapon as it is held, clamped to the int range, or 0 if it
// cannot be swung. Both hands double the strength. With a light weapon, up to bulk 3, high
// dexterity can make up for strength.
[[nodiscard]] int wielded_swing_speed(const WieldedWeapon& weapon);

// Returns the base speed cap (null_speed) of a wielder with these skills.
[[nodiscard]] int swing_speed_limit(int dexterity, int attack_skill, int stealth_skill);

// Returns the energy for attacks that combined_swing_speed() gives each round, before race and
// specialization. 0 for a weapon that cannot be swung.
[[nodiscard]] int swing_energy(int combined_speed);

} // namespace rots::equipment_ratings

#endif
