#ifndef ROTS_CLASS_CATALOG_PROFESSION_POINTS_H
#define ROTS_CLASS_CATALOG_PROFESSION_POINTS_H

#include <array>
#include <optional>
#include <string>

namespace rots::class_catalog {

// Profession indexes into a split; slot 0 is the general profession.
inline constexpr int PROFESSION_GENERAL = 0;
inline constexpr int PROFESSION_MAGE = 1;
inline constexpr int PROFESSION_MYSTIC = 2;
inline constexpr int PROFESSION_RANGER = 3;
inline constexpr int PROFESSION_WARRIOR = 4;

// Most points a new character may spread across the four professions.
inline constexpr int CREATION_POINT_BUDGET = 150;

// Most points the creation dialogue lets one profession hold while a player is still adjusting.
inline constexpr int CREATION_POINT_STEP_CAP = 165;

// Validated allocation of creation points across the four professions: each non-negative and
// summing to at most CREATION_POINT_BUDGET.
class ProfessionPoints {
public:
    // Points per profession, indexed by PROFESSION_MAGE through PROFESSION_WARRIOR; slot 0 unused.
    using Split = std::array<int, PROFESSION_WARRIOR + 1>;

    // Validates split and returns a ProfessionPoints if valid; otherwise returns std::nullopt and
    // writes the reason to out_error_message. Slot 0 is ignored.
    [[nodiscard]] static std::optional<ProfessionPoints> create(const Split& split, std::string& out_error_message);

    // Returns the points in one profession, PROFESSION_MAGE to PROFESSION_WARRIOR; 0 for any
    // other value.
    [[nodiscard]] int points(int profession) const;

    // Returns the total points allocated across all four professions.
    [[nodiscard]] int total() const;

    // Returns the validated split with slot 0 set to zero.
    [[nodiscard]] const Split& split() const { return points_split; }

private:
    // Wraps a split already validated by create().
    explicit ProfessionPoints(const Split& split);

    // Validated profession point counts indexed by PROFESSION_*; slot 0 is always zero.
    Split points_split;
};

} // namespace rots::class_catalog

#endif
