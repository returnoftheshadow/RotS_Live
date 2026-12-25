#include "rots/roster_order/roster_order.h"

#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>

namespace rots::roster_order {

static_assert(
    std::tuple_size_v<decltype(RosterRow::points)> == class_catalog::PROFESSION_WARRIOR + 1);

namespace {

    // Every sort a name is stored for.
    constexpr std::array<RosterSort, 5> ROSTER_SORTS { RosterSort::ACCOUNT, RosterSort::NAME,
        RosterSort::LEVEL, RosterSort::RACE, RosterSort::SIDE };

    // Returns the profession filter asks for. filter must not be NONE.
    int filtered_profession(RosterFilter filter)
    {
        switch (filter) {
        case RosterFilter::RANGER:
            return class_catalog::PROFESSION_RANGER;
        case RosterFilter::MYSTIC:
            return class_catalog::PROFESSION_MYSTIC;
        case RosterFilter::MAGE:
            return class_catalog::PROFESSION_MAGE;
        default:
            return class_catalog::PROFESSION_WARRIOR;
        }
    }

    // True when no profession of the character is stronger than the filtered one.
    bool matches(const RosterRow& row, RosterFilter filter)
    {
        if (filter == RosterFilter::NONE) {
            return true;
        }

        if (!row.readable) {
            return false;
        }

        const auto strength = [&row](int profession) -> int {
            return class_catalog::profession_coefficient(
                row.points[profession], profession, row.race);
        };
        const int target_profession = filtered_profession(filter);
        const int wanted = strength(target_profession);
        for (int profession = class_catalog::PROFESSION_MAGE;
            profession <= class_catalog::PROFESSION_WARRIOR; ++profession) {
            if (strength(profession) > wanted) {
                return false;
            }
        }
        return true;
    }

    // True when left is listed before right. sort must not be ACCOUNT.
    bool comes_before(const RosterRow& left, const RosterRow& right, RosterSort sort)
    {
        if (!left.readable || !right.readable) {
            return left.readable && !right.readable;
        }

        switch (sort) {
        case RosterSort::LEVEL:
            return left.level > right.level;
        case RosterSort::RACE:
            return left.race < right.race;
        case RosterSort::NAME:
            return ascii::less_ignoring_case(left.name, right.name);
        default:
            break;
        }

        const RosterSide left_side = roster_side(left.race);
        const RosterSide right_side = roster_side(right.race);
        if (left_side != right_side) {
            return left_side < right_side;
        }
        return ascii::less_ignoring_case(left.name, right.name);
    }

} // namespace

std::vector<std::size_t> order_roster(
    const std::vector<RosterRow>& rows, RosterSort sort, RosterFilter filter)
{
    std::vector<std::size_t> order;
    for (std::size_t position = 0; position < rows.size(); ++position) {
        if (matches(rows[position], filter)) {
            order.push_back(position);
        }
    }

    if (sort != RosterSort::ACCOUNT) {
        std::stable_sort(
            order.begin(), order.end(), [&rows, sort](std::size_t left, std::size_t right) -> bool {
                return comes_before(rows[left], rows[right], sort);
            });
    }

    if (order.size() > MAX_ROSTER_ROWS) {
        order.resize(MAX_ROSTER_ROWS);
    }
    return order;
}

RosterSide roster_side(int race)
{
    if (race == class_catalog::RACE_GOD) {
        return RosterSide::GODS;
    }

    if (race >= class_catalog::RACE_HUMAN && race <= class_catalog::RACE_BEORNING) {
        return RosterSide::LIGHT;
    }

    if (race == class_catalog::RACE_URUK_LHUTH || race == class_catalog::RACE_HARADRIM) {
        return RosterSide::THIRD;
    }
    return RosterSide::DARK;
}

const char* roster_sort_name(RosterSort sort)
{
    switch (sort) {
    case RosterSort::NAME:
        return "name";
    case RosterSort::LEVEL:
        return "level";
    case RosterSort::RACE:
        return "race";
    case RosterSort::SIDE:
        return "side";
    default:
        return "";
    }
}

std::optional<RosterSort> find_roster_sort(std::string_view name)
{
    const auto found = std::find_if(ROSTER_SORTS.begin(), ROSTER_SORTS.end(),
        [name](RosterSort sort) -> bool { return name == roster_sort_name(sort); });
    if (found == ROSTER_SORTS.end()) {
        return std::nullopt;
    }
    return *found;
}

} // namespace rots::roster_order
