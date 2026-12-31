#include "rots/roster_order/roster_order.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace rots::roster_order;

// Race numbers as saved.
constexpr int GOD = 0;
constexpr int HUMAN = 1;
constexpr int BEORNING = 6;
constexpr int URUK_HAI = 11;
constexpr int ORC = 13;
constexpr int URUK_LHUTH = 15;
constexpr int HARADRIM = 18;

// Slots of RosterRow::points.
constexpr int MAGE = 1;
constexpr int WARRIOR = 4;

const std::vector<RosterSort> ALL_SORTS { RosterSort::ACCOUNT, RosterSort::NAME, RosterSort::LEVEL,
    RosterSort::RACE, RosterSort::SIDE };
const std::vector<RosterFilter> ALL_FILTERS { RosterFilter::NONE, RosterFilter::WARRIOR,
    RosterFilter::RANGER, RosterFilter::MYSTIC, RosterFilter::MAGE };

RosterRow make_row(std::string_view name, int level, int race)
{
    RosterRow row;
    row.name = name;
    row.level = level;
    row.race = race;
    row.readable = true;
    return row;
}

// Returns a level 10 character with points in each profession, mage first.
RosterRow make_classed_row(
    std::string_view name, int race, int mage, int mystic, int ranger, int warrior)
{
    RosterRow row = make_row(name, 10, race);
    row.points = { 0, mage, mystic, ranger, warrior };
    return row;
}

RosterRow make_unreadable_row(std::string_view name)
{
    RosterRow row;
    row.name = name;
    return row;
}

std::vector<std::string> ordered_names(
    const std::vector<RosterRow>& rows, RosterSort sort, RosterFilter filter = RosterFilter::NONE)
{
    const std::vector<std::size_t> order = order_roster(rows, sort, filter);
    std::vector<std::string> names;
    names.reserve(order.size());
    for (const std::size_t position : order) {
        names.emplace_back(rows[position].name);
    }
    return names;
}

using Names = std::vector<std::string>;

TEST(RosterOrder, EachSortOrdersByItsKeyAndKeepsEqualRowsInOrder)
{
    const std::vector<RosterRow> rows { make_row("dora", 10, ORC), make_row("Bob", 30, HARADRIM),
        make_row("carl", 10, HUMAN), make_row("Abe", 20, GOD), make_row("eve", 30, HUMAN),
        make_row("fay", 5, URUK_LHUTH), make_row("gil", 5, URUK_HAI),
        make_row("hal", 5, BEORNING) };
    EXPECT_EQ(ordered_names(rows, RosterSort::ACCOUNT),
        (Names { "dora", "Bob", "carl", "Abe", "eve", "fay", "gil", "hal" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::NAME),
        (Names { "Abe", "Bob", "carl", "dora", "eve", "fay", "gil", "hal" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::LEVEL),
        (Names { "Bob", "eve", "Abe", "dora", "carl", "fay", "gil", "hal" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::RACE),
        (Names { "Abe", "carl", "eve", "hal", "gil", "dora", "fay", "Bob" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::SIDE),
        (Names { "Abe", "carl", "eve", "hal", "dora", "gil", "Bob", "fay" }));
}

TEST(RosterOrder, UnreadableCharactersComeLastInRosterOrderExceptWhenUnsorted)
{
    const std::vector<RosterRow> rows { make_unreadable_row("zed"), make_row("bob", 1, GOD),
        make_unreadable_row("abe"), make_row("ann", 1, GOD) };
    EXPECT_EQ(ordered_names(rows, RosterSort::ACCOUNT), (Names { "zed", "bob", "abe", "ann" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::NAME), (Names { "ann", "bob", "zed", "abe" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::LEVEL), (Names { "bob", "ann", "zed", "abe" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::RACE), (Names { "bob", "ann", "zed", "abe" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::SIDE), (Names { "ann", "bob", "zed", "abe" }));
}

TEST(RosterOrder, AFilterKeepsEveryCharacterStrongestInItsProfession)
{
    const std::vector<RosterRow> rows { make_classed_row("mage", HUMAN, 60, 30, 30, 30),
        make_classed_row("mystic", HUMAN, 30, 60, 30, 30),
        make_classed_row("ranger", HUMAN, 30, 30, 60, 30),
        make_classed_row("warrior", HUMAN, 30, 30, 30, 60),
        make_classed_row("gish", HUMAN, 60, 0, 0, 60), make_unreadable_row("lost") };
    const auto kept = [&rows](RosterFilter filter) -> Names {
        return ordered_names(rows, RosterSort::ACCOUNT, filter);
    };
    EXPECT_EQ(kept(RosterFilter::MAGE), (Names { "mage", "gish" }));
    EXPECT_EQ(kept(RosterFilter::MYSTIC), (Names { "mystic" }));
    EXPECT_EQ(kept(RosterFilter::RANGER), (Names { "ranger" }));
    EXPECT_EQ(kept(RosterFilter::WARRIOR), (Names { "warrior", "gish" }));
    EXPECT_EQ(kept(RosterFilter::NONE).size(), rows.size());
}

// The coefficients are 1000 for 100 points and 900 for 81, and an Uruk-Hai mage loses 100.
TEST(RosterOrder, AFilterComparesStrengthAfterTheRacesPenalty)
{
    const std::vector<RosterRow> rows { make_classed_row("behind", URUK_HAI, 100, 0, 0, 82),
        make_classed_row("level", URUK_HAI, 100, 0, 0, 81),
        make_classed_row("ahead", URUK_HAI, 100, 0, 0, 80),
        make_classed_row("human", HUMAN, 100, 0, 0, 99) };
    EXPECT_EQ(ordered_names(rows, RosterSort::ACCOUNT, RosterFilter::MAGE),
        (Names { "level", "ahead", "human" }));
    EXPECT_EQ(ordered_names(rows, RosterSort::ACCOUNT, RosterFilter::WARRIOR),
        (Names { "behind", "level" }));
}

TEST(RosterOrder, TwoHundredRowsAreShownAfterSortingAndFiltering)
{
    std::vector<RosterRow> rows;
    rows.reserve(250);
    for (int level = 1; level <= 250; ++level) {
        int profession = WARRIOR;
        if (level <= 20) {
            profession = MAGE;
        }
        rows.push_back(make_row("same", level, HUMAN));
        rows.back().points[profession] = 100;
    }
    const std::vector<std::size_t> unsorted = order_roster(rows, RosterSort::ACCOUNT, RosterFilter::NONE);
    ASSERT_EQ(unsorted.size(), 200u);
    EXPECT_EQ(unsorted.front(), 0u);
    EXPECT_EQ(unsorted.back(), 199u);
    const std::vector<std::size_t> sorted = order_roster(rows, RosterSort::LEVEL, RosterFilter::WARRIOR);
    ASSERT_EQ(sorted.size(), 200u);
    EXPECT_EQ(sorted.front(), 249u);
    EXPECT_EQ(sorted.back(), 50u);
    EXPECT_EQ(order_roster(rows, RosterSort::LEVEL, RosterFilter::MAGE).size(), 20u);
    EXPECT_TRUE(order_roster({ }, RosterSort::SIDE, RosterFilter::NONE).empty());
}

// Random rosters with few distinct keys, so ties are common. Each pair of neighbours must be in
// order, and each tie in roster order. The C++ standard fixes what std::mt19937 returns but not
// what its distributions do, so a remainder keeps the rosters the same everywhere.
TEST(RosterOrder, RandomRostersAreOrderedPairByPair)
{
    std::mt19937 random(20261216);
    const auto pick = [&random](int lowest, int highest) -> int {
        const int count = highest - lowest + 1;
        return lowest + static_cast<int>(random() % static_cast<std::mt19937::result_type>(count));
    };
    const auto key = [](const RosterRow& row, RosterSort sort) -> std::string {
        // The keys have fixed widths, so comparing text compares numbers.
        std::string name(row.name);
        std::transform(name.begin(), name.end(), name.begin(), [](char letter) -> char {
            if (letter < 'a') {
                return static_cast<char>(letter + 32);
            }
            return letter;
        });
        switch (sort) {
        case RosterSort::NAME:
            return name;
        case RosterSort::LEVEL:
            return std::to_string(1000 - row.level);
        case RosterSort::RACE:
            return std::to_string(100 + row.race);
        default: {
            const RosterSide side = roster_side(row.race);
            return std::to_string(static_cast<int>(side)) + name;
        }
        }
    };
    const std::vector<std::string> names { "ann", "Ann", "bob", "Cid", "dan" };
    for (int round = 0; round < 200; ++round) {
        std::vector<RosterRow> rows;
        const int size = pick(0, 30);
        rows.reserve(static_cast<std::size_t>(size));
        for (int count = 0; count < size; ++count) {
            const auto name_index = static_cast<std::size_t>(pick(0, 4));
            const int race = pick(0, 20);
            const int mage = pick(0, 5);
            const int mystic = pick(0, 5);
            const int ranger = pick(0, 5);
            const int warrior = pick(0, 5);
            RosterRow row = make_classed_row(
                names[name_index], race, mage, mystic, ranger, warrior);
            row.level = pick(1, 3);
            row.readable = pick(0, 4) != 0;
            rows.push_back(row);
        }

        for (const RosterSort sort : ALL_SORTS) {
            for (const RosterFilter filter : ALL_FILTERS) {
                const std::vector<std::size_t> order = order_roster(rows, sort, filter);
                for (std::size_t place = 1; place < order.size(); ++place) {
                    const RosterRow& earlier = rows[order[place - 1]];
                    const RosterRow& later = rows[order[place]];
                    const bool tie = sort == RosterSort::ACCOUNT
                        || (!earlier.readable && !later.readable)
                        || (earlier.readable && later.readable
                            && key(earlier, sort) == key(later, sort));
                    if (tie) {
                        ASSERT_LT(order[place - 1], order[place]);
                    } else {
                        ASSERT_TRUE(earlier.readable);
                        ASSERT_TRUE(!later.readable || key(earlier, sort) < key(later, sort));
                    }
                }
            }
        }
    }
}

TEST(RosterSide, EveryRaceNumberHasASide)
{
    for (int race = -1; race <= 21; ++race) {
        SCOPED_TRACE(race);
        RosterSide expected = RosterSide::DARK;
        if (race == GOD) {
            expected = RosterSide::GODS;
        } else if (race >= HUMAN && race <= BEORNING) {
            expected = RosterSide::LIGHT;
        } else if (race == URUK_LHUTH || race == HARADRIM) {
            expected = RosterSide::THIRD;
        }
        EXPECT_EQ(roster_side(race), expected);
    }
}

TEST(RosterSortNames, EverySortIsFoundByTheNameItIsStoredUnder)
{
    const Names names { "", "name", "level", "race", "side" };
    for (std::size_t index = 0; index < ALL_SORTS.size(); ++index) {
        EXPECT_EQ(roster_sort_name(ALL_SORTS[index]), names[index]);
        EXPECT_EQ(find_roster_sort(names[index]), ALL_SORTS[index]);
    }
    EXPECT_STREQ(roster_sort_name(static_cast<RosterSort>(99)), "");

    for (const std::string_view unknown : { "Name", "SIDE", " level", "race ", "account" }) {
        EXPECT_EQ(find_roster_sort(unknown), std::nullopt) << unknown;
    }
}

} // namespace
