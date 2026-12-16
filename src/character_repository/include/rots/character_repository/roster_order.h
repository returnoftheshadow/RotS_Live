#ifndef ROTS_CHARACTER_REPOSITORY_ROSTER_ORDER_H
#define ROTS_CHARACTER_REPOSITORY_ROSTER_ORDER_H

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

// Decides which of an account's characters a roster shows, and in what order.
namespace rots::character_repository {

// Most characters one roster shows.
inline constexpr std::size_t MAX_ROSTER_ROWS = 200;

// What a roster is ordered by.
enum class RosterSort {
    ACCOUNT, // The order the characters joined the account.
    NAME, // Alphabetical, ignoring case.
    LEVEL, // Highest first.
    RACE, // By race number.
    SIDE // By RosterSide, then by name.
};

// Which characters a roster keeps: all of them, or those strongest in one profession. Several
// equally strong professions all count.
enum class RosterFilter {
    NONE,
    WARRIOR,
    RANGER,
    MYSTIC,
    MAGE
};

// The side a race belongs to, in the order a roster lists them.
enum class RosterSide {
    GODS,
    LIGHT,
    DARK, // Also every number no race uses.
    THIRD
};

// What ordering needs to know of one character.
struct RosterRow {
    std::string_view name; // Borrowed during the call.
    int level = 0; // Ignored, like race and points, when the character cannot be read.
    int race = 0; // RACE_* number.
    std::array<int, 5> points { }; // Profession points by PROFESSION_* number; slot 0 unused.
    bool readable = false; // False when the saved character could not be read.
};

// Returns the positions in rows that a roster shows, in order. Equal characters keep the order of
// rows. Unreadable ones come last under every sort but ACCOUNT, and only without a filter. The
// result is cut to MAX_ROSTER_ROWS.
[[nodiscard]] std::vector<std::size_t> order_roster(
    const std::vector<RosterRow>& rows, RosterSort sort, RosterFilter filter);

// Returns the side race belongs to.
[[nodiscard]] RosterSide roster_side(int race);

// Returns the null-terminated text an account stores for sort; empty for ACCOUNT.
[[nodiscard]] const char* roster_sort_name(RosterSort sort);

// Returns the sort stored as name, or nothing when no sort is. Case and spaces count.
[[nodiscard]] std::optional<RosterSort> find_roster_sort(std::string_view name);

} // namespace rots::character_repository

#endif
