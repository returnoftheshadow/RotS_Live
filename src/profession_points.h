#ifndef PROFESSION_POINTS_H
#define PROFESSION_POINTS_H

#include "professions.h"

#include <array>
#include <optional>
#include <string>

struct char_data;
struct char_prof_data;

// Most points a new character may spread across the four professions.
constexpr int CREATION_POINT_BUDGET = 150;

// Most points the creation dialogue lets one profession hold while a player is still adjusting.
// A finished split never reaches it, because the budget is lower.
constexpr int CREATION_POINT_STEP_CAP = 165;

// A character class: points across mage, mystic, ranger and warrior that a player could finish
// creation with, none below zero and no more than CREATION_POINT_BUDGET in total. Instances
// come only from the factories, which enforce that.
class ProfessionPoints {
public:
    // Points per profession, indexed like prof_coof: PROF_MAGE to PROF_WARRIOR, slot 0 unused.
    using Split = std::array<int, MAX_PROFS + 1>;

    // Returns the split if a player could finish creation with it; otherwise nothing, with the
    // reason in out_error_message. Slot 0 is ignored.
    [[nodiscard]] static std::optional<ProfessionPoints> create(const Split& split, std::string& out_error_message);

    // Returns the points a character has allotted, under the same rule as create().
    [[nodiscard]] static std::optional<ProfessionPoints> from_character(
        const char_data& character, std::string& out_error_message);

    // Returns the points in one profession, PROF_MAGE to PROF_WARRIOR; 0 for any other value.
    int points(int profession) const;

    // Returns the points used across all four professions.
    int total() const;

    // Sets a character's profession points to this split. A character without profession data
    // is left unchanged and the problem is logged.
    void apply_to(char_data& character) const;

    // Returns whether profession_data holds exactly these points in the four professions. The
    // data may be any spread, including one over budget while a player is still adjusting.
    [[nodiscard]] bool matches(const char_prof_data& profession_data) const;

private:
    // Wraps a split create() has already checked.
    explicit ProfessionPoints(const Split& split);

    // The checked points; slot 0 is zero and the total is within the budget (see the class
    // comment).
    Split split;
};

// Returns the points a character in the creation dialogue has allotted so far, which may still be
// over budget while the player is adjusting. 0 for a character without profession data.
int points_used(const char_data& character);

#endif /* PROFESSION_POINTS_H */
