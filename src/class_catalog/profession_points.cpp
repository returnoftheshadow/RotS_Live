#include "rots/class_catalog/profession_points.h"

#include <cstddef>
#include <numeric>

namespace rots::class_catalog {

ProfessionPoints::ProfessionPoints(const Split& split)
    : points_split(split)
{
}

std::optional<ProfessionPoints> ProfessionPoints::create(const Split& split, std::string& out_error_message)
{
    int total_points = 0;
    for (int profession = PROFESSION_MAGE; profession <= PROFESSION_WARRIOR; ++profession) {
        const int profession_points = split[static_cast<std::size_t>(profession)];
        if (profession_points < 0) {
            out_error_message = "Profession points cannot be negative.";
            return std::nullopt;
        }

        // Checked before summing so huge values cannot overflow total_points.
        if (profession_points > CREATION_POINT_BUDGET) {
            const std::string budget_text = std::to_string(CREATION_POINT_BUDGET);
            out_error_message = "One profession has more than " + budget_text + " points.";
            return std::nullopt;
        }
        total_points += profession_points;
    }

    if (total_points > CREATION_POINT_BUDGET) {
        const std::string total_text = std::to_string(total_points);
        const std::string budget_text = std::to_string(CREATION_POINT_BUDGET);
        out_error_message = "Profession points total " + total_text + "; the most is " + budget_text + ".";
        return std::nullopt;
    }

    Split checked_split = split;
    checked_split[PROFESSION_GENERAL] = 0;
    return ProfessionPoints(checked_split);
}

int ProfessionPoints::points(int profession) const
{
    if (profession < PROFESSION_MAGE || profession > PROFESSION_WARRIOR) {
        return 0;
    }
    return points_split[static_cast<std::size_t>(profession)];
}

int ProfessionPoints::total() const
{
    return std::accumulate(points_split.begin(), points_split.end(), 0);
}

} // namespace rots::class_catalog
