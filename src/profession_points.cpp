#include "profession_points.h"

#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>

static_assert(PROF_GENERAL == rots::class_catalog::PROFESSION_GENERAL);
static_assert(PROF_MAGE == rots::class_catalog::PROFESSION_MAGE);
static_assert(PROF_CLERIC == rots::class_catalog::PROFESSION_MYSTIC);
static_assert(PROF_RANGER == rots::class_catalog::PROFESSION_RANGER);
static_assert(PROF_WARRIOR == rots::class_catalog::PROFESSION_WARRIOR);
static_assert(MAX_PROFS == rots::class_catalog::PROFESSION_WARRIOR);

namespace {

// Separates the operation from the message in a logged failure.
constexpr std::string_view LOG_SEPARATOR = ": ";

// Logs message after operation, the name server administrators see in the log; it need not be the
// calling function's.
void log_failure(std::string_view operation, std::string_view message)
{
    std::string line;
    line.reserve(operation.size() + LOG_SEPARATOR.size() + message.size());
    line.append(operation);
    line.append(LOG_SEPARATOR);
    line.append(message);
    log(line.c_str());
}

} // namespace

std::optional<ProfessionPoints> allotted_points(const char_data& character, std::string& out_error_message)
{
    if (character.profs == nullptr) {
        out_error_message = "The character has no profession data.";
        log_failure("from_character", out_error_message);
        return std::nullopt;
    }

    ProfessionPoints::Split split {};
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        split[profession] = character.profs->prof_coof[profession];
    }
    return ProfessionPoints::create(split, out_error_message);
}

void set_profession_points(char_data& character, const ProfessionPoints& points)
{
    if (character.profs == nullptr) {
        log_failure("apply_to", "the character has no profession data.");
        return;
    }

    const ProfessionPoints::Split& split = points.split();
    const auto split_begin = split.begin();
    const auto split_end = split.end();
    int* const character_points = std::begin(character.profs->prof_coof);
    std::copy(split_begin, split_end, character_points);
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
