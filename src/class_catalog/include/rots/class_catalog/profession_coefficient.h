#ifndef ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H
#define ROTS_CLASS_CATALOG_PROFESSION_COEFFICIENT_H

#include "rots/class_catalog/profession_points.h"

namespace rots::class_catalog {

// Most profession points that still raise the coefficient.
inline constexpr int MAX_COEFFICIENT_POINTS = 170;

// Returns 100 times the square root of points, rounded down. Points below 0 clamp to 0 and
// points above MAX_COEFFICIENT_POINTS clamp to MAX_COEFFICIENT_POINTS.
[[nodiscard]] int square_root_coefficient(int points);

// Returns 200 times the square root of value, rounded down. Precondition: value >= 0.
[[nodiscard]] int doubled_square_root_coefficient(int value);

// Returns the effective profession coefficient for points in profession for race, before level
// scaling. May be negative for penalized race and profession combinations.
[[nodiscard]] int profession_coefficient(int points, int profession, int race);

// Returns the hit-point scaling coefficient for a character's profession-point split and race.
// Precondition: no entry in points is negative.
[[nodiscard]] int hit_point_coefficient(const ProfessionPoints::Split& points, int race);

} // namespace rots::class_catalog

#endif
