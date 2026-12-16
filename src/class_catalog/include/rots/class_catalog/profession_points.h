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
// A finished split never reaches it, because the budget is lower.
inline constexpr int CREATION_POINT_STEP_CAP = 165;

// One valid split of creation points across the four professions: none below zero and no more
// than CREATION_POINT_BUDGET in total.
class ProfessionPoints {
public:
    // Points per profession, PROFESSION_MAGE to PROFESSION_WARRIOR; slot 0 unused.
    using Split = std::array<int, PROFESSION_WARRIOR + 1>;

    // Returns the split if a player could finish creation with it; otherwise nothing, with the
    // reason in out_error_message. Slot 0 is ignored.
    [[nodiscard]] static std::optional<ProfessionPoints> create(const Split& split, std::string& out_error_message);

    // Returns the points in one profession, PROFESSION_MAGE to PROFESSION_WARRIOR; 0 for any
    // other value.
    [[nodiscard]] int points(int profession) const;

    // Returns the points used across all four professions.
    [[nodiscard]] int total() const;

    // Returns the whole split, with slot 0 zero.
    [[nodiscard]] const Split& split() const { return m_split; }

private:
    // Wraps a split create() has already checked.
    explicit ProfessionPoints(const Split& split);

    // The checked points; slot 0 is zero.
    Split m_split;
};

} // namespace rots::class_catalog

#endif
