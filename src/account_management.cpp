#include "account_management.h"
#include "roster_cache.h"
#include "rots/roster_order/roster_order.h"

#include <algorithm>
#include <iterator>
#include <tuple>

namespace account {

namespace {
    namespace roster = rots::roster_order;

    // Whether a roster sort or filter has the same number here and in the library; the roster
    // functions below convert between the two by number.
    template <class LiveChoice, class SharedChoice>
    constexpr bool same_number(LiveChoice live_choice, SharedChoice shared_choice)
    {
        return static_cast<int>(live_choice) == static_cast<int>(shared_choice);
    }

    static_assert(same_number(RosterSort::Account, roster::RosterSort::ACCOUNT));
    static_assert(same_number(RosterSort::Name, roster::RosterSort::NAME));
    static_assert(same_number(RosterSort::Level, roster::RosterSort::LEVEL));
    static_assert(same_number(RosterSort::Race, roster::RosterSort::RACE));
    static_assert(same_number(RosterSort::Side, roster::RosterSort::SIDE));
    static_assert(same_number(RosterFilter::None, roster::RosterFilter::NONE));
    static_assert(same_number(RosterFilter::Warrior, roster::RosterFilter::WARRIOR));
    static_assert(same_number(RosterFilter::Ranger, roster::RosterFilter::RANGER));
    static_assert(same_number(RosterFilter::Mystic, roster::RosterFilter::MYSTIC));
    static_assert(same_number(RosterFilter::Mage, roster::RosterFilter::MAGE));
} // namespace

std::vector<size_t> ordered_roster_indices(const std::string& root_directory,
    const AccountData& account, RosterSort sort, RosterFilter filter)
{
    static_assert(std::tuple_size_v<decltype(roster::RosterRow::points)> == MAX_PROFS + 1);
    std::vector<roster::RosterRow> rows;
    for (const std::string& character_name : account.characters) {
        roster_cache::RosterSummary summary {};
        roster_cache::get(root_directory, account.account_name, character_name, &summary);

        roster::RosterRow& row = rows.emplace_back();
        row.name = character_name;
        row.level = summary.level;
        row.race = summary.race;
        row.readable = summary.readable;
        std::copy(std::begin(summary.prof_coof), std::end(summary.prof_coof), row.points.begin());
    }

    // MAX_ROSTER_ROWS also keeps a roster well below the ~585 rows that would overflow a
    // descriptor's LARGE_BUFSIZE.
    return roster::order_roster(rows, static_cast<roster::RosterSort>(sort),
        static_cast<roster::RosterFilter>(filter));
}

const char* roster_sort_to_string(RosterSort sort)
{
    return roster::roster_sort_name(static_cast<roster::RosterSort>(sort));
}

bool roster_sort_from_string(const std::string& value, RosterSort* sort)
{
    if (sort == nullptr)
        return false;

    const auto found = roster::find_roster_sort(value);
    if (!found) {
        return false;
    }

    *sort = static_cast<RosterSort>(*found);
    return true;
}

} // namespace account
