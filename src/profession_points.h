#ifndef PROFESSION_POINTS_H
#define PROFESSION_POINTS_H

#include "professions.h"
#include "rots/class_catalog/profession_points.h"

#include <optional>
#include <string>

struct char_data;

using rots::class_catalog::CREATION_POINT_BUDGET;
using rots::class_catalog::CREATION_POINT_STEP_CAP;
using rots::class_catalog::ProfessionPoints;

// Returns the points a character has allotted if a player could finish creation with them;
// otherwise nothing, with the reason in out_error_message. Missing profession data is also logged.
[[nodiscard]] std::optional<ProfessionPoints> allotted_points(
    const char_data& character, std::string& out_error_message);

// Sets a character's profession points to this split. A character without profession data is left
// unchanged and the problem is logged.
void set_profession_points(char_data& character, const ProfessionPoints& points);

// Returns the points a character in the creation dialogue has allotted so far, which may still be
// over budget while the player is adjusting. 0 for a character without profession data.
int points_used(const char_data& character);

#endif /* PROFESSION_POINTS_H */
