#ifndef ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H
#define ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H

namespace rots::class_catalog {

// Most profession points that still raise the coefficient.
inline constexpr int MAX_COEFFICIENT_POINTS = 170;

// Returns 100 times the square root of points, rounded down. Points below 0 count as 0 and
// points above MAX_COEFFICIENT_POINTS count as that many.
[[nodiscard]] int square_root_coefficient(int points);

// Returns how strong points in one of the four professions make a character of race, before any
// level is applied: the square root coefficient, less what an Orc loses in every profession and
// an Uruk-Hai loses as a mage.
[[nodiscard]] int profession_coefficient(int points, int profession, int race);

} // namespace rots::class_catalog

#endif
