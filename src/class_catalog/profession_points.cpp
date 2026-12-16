#include "rots/class_catalog/profession_points.h"

#include <numeric>

namespace rots::class_catalog {

ProfessionPoints::ProfessionPoints(const Split& split)
    : m_split(split)
{
}

std::optional<ProfessionPoints> ProfessionPoints::create(const Split& split, std::string& out_error_message)
{
    int total_points = 0;
    for (int profession = PROFESSION_MAGE; profession <= PROFESSION_WARRIOR; ++profession) {
        const int profession_points = split[profession];
        if (profession_points < 0) {
            out_error_message = "Profession points cannot be negative.";
            return std::nullopt;
        }
        // Checked before summing so huge values cannot overflow total_points.
        if (profession_points > CREATION_POINT_BUDGET) {
            out_error_message = "One profession has more than " + std::to_string(CREATION_POINT_BUDGET) + " points.";
            return std::nullopt;
        }
        total_points += profession_points;
    }

    if (total_points > CREATION_POINT_BUDGET) {
        out_error_message = "Profession points total " + std::to_string(total_points) + "; the most is "
            + std::to_string(CREATION_POINT_BUDGET) + ".";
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
    return m_split[profession];
}

int ProfessionPoints::total() const
{
    return std::accumulate(m_split.begin(), m_split.end(), 0);
}

} // namespace rots::class_catalog
