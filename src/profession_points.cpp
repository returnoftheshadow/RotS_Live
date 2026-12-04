#include "profession_points.h"

#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

namespace {

// Separates the function name from the message in a logged failure.
constexpr std::string_view LOG_SEPARATOR = ": ";

void log_failure(std::string_view function_name, std::string_view message)
{
    std::string line;
    line.reserve(function_name.size() + LOG_SEPARATOR.size() + message.size());
    line.append(function_name);
    line.append(LOG_SEPARATOR);
    line.append(message);
    log(line.c_str());
}

} // namespace

ProfessionPoints::ProfessionPoints(const Split& split)
    : split(split)
{
}

std::optional<ProfessionPoints> ProfessionPoints::create(const Split& split, std::string& out_error_message)
{
    int total_points = 0;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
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
    checked_split[PROF_GENERAL] = 0;
    return ProfessionPoints(checked_split);
}

std::optional<ProfessionPoints> ProfessionPoints::from_character(const char_data& character, std::string& out_error_message)
{
    if (character.profs == nullptr) {
        out_error_message = "The character has no profession data.";
        log_failure(__func__, out_error_message);
        return std::nullopt;
    }

    Split split {};
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        split[profession] = character.profs->prof_coof[profession];
    }
    return create(split, out_error_message);
}

int ProfessionPoints::points(int profession) const
{
    if (profession < PROF_MAGE || profession > PROF_WARRIOR) {
        log_failure(__func__, "profession " + std::to_string(profession) + " is not one of the four.");
        return 0;
    }
    return split[profession];
}

int ProfessionPoints::total() const
{
    int total_points = 0;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        total_points += split[profession];
    }
    return total_points;
}

void ProfessionPoints::apply_to(char_data& character) const
{
    if (character.profs == nullptr) {
        log_failure(__func__, "the character has no profession data.");
        return;
    }

    const auto split_begin = split.begin();
    const auto split_end = split.end();
    int* const character_points = std::begin(character.profs->prof_coof);
    std::copy(split_begin, split_end, character_points);
}

bool ProfessionPoints::matches(const char_prof_data& profession_data) const
{
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        if (split[profession] != profession_data.prof_coof[profession]) {
            return false;
        }
    }
    return true;
}

int points_used(const char_data& character)
{
    if (character.profs == nullptr) {
        log_failure(__func__, "the character has no profession data.");
        return 0;
    }

    int total_points = 0;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        total_points += character.profs->prof_coof[profession];
    }
    return total_points;
}
