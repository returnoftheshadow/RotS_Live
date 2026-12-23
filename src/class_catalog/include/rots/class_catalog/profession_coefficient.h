#ifndef ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H
#define ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H

#include "rots/class_catalog/profession_points.h"

namespace rots::class_catalog {

// Most profession points that still raise the coefficient.
inline constexpr int MAX_COEFFICIENT_POINTS = 170;

// Returns 100 times the square root of points, rounded down. Points below 0 count as 0 and
// points above MAX_COEFFICIENT_POINTS count as that many.
[[nodiscard]] int square_root_coefficient(int points);

// Returns 200 times the square root of value, rounded down. value must not be negative.
[[nodiscard]] int doubled_square_root_coefficient(int value);

// Returns how strong points in a profession make a character of race, before any level is applied:
// the square root coefficient, two thirds of it for an Orc, and 100 less for an Uruk-Hai mage, who
// can end below 0.
[[nodiscard]] int profession_coefficient(int points, int profession, int race);

// Returns how strongly a split of profession points favours hit points: 200 times the square root
// of the weighted points, rounded down. Warrior points count three times, ranger points twice,
// mystic points once and mage points not at all; an Orc's total counts four sevenths. No points
// may be negative.
[[nodiscard]] int hit_point_coefficient(const ProfessionPoints::Split& points, int race);

} // namespace rots::class_catalog

#endif
