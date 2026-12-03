#include "creation_points.h"

#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>

namespace {

// The standard classes the creation menu offers, in menu order, by menu letter, with their points
// per profession indexed like prof_coof.
const prof_type STANDARD_CLASSES[DEFAULT_PROFS] = {
    { 't', "Mystic", { 0, 25, 100, 9, 16 } },
    { 'r', "Ranger", { 0, 16, 9, 100, 25 } },
    { 'w', "Warrior", { 0, 9, 16, 25, 100 } },
    { 'm', "Mage", { 0, 100, 25, 16, 9 } },
    { 'n', "Conjurer", { 0, 64, 64, 9, 13 } },
    { 'i', "Wizard", { 0, 121, 16, 9, 4 } },
    { 'h', "Healer", { 0, 25, 121, 0, 4 } },
    { 's', "Swashbuckler", { 0, 9, 13, 64, 64 } },
    { 'b', "Barbarian", { 0, 0, 4, 25, 121 } },
    { 'a', "Adventurer", { 0, 36, 36, 36, 42 } },
};

static_assert(std::size(prof_type {}.Class_points) == MAX_PROFS + 1,
    "a standard class has one entry per prof_coof slot");

constexpr std::string_view LOG_SEPARATOR = ": ";

// The class menu's layout: classes per row, the indent before each row and the width of each
// column but the last. A label too wide to leave MIN_GAP spaces in its column still gets MIN_GAP
// spaces after it.
constexpr int CLASS_MENU_COLUMNS = 4;
constexpr std::string_view CLASS_MENU_INDENT = "  ";
constexpr std::size_t CLASS_MENU_COLUMN_WIDTH = 13;
constexpr std::size_t CLASS_MENU_MIN_GAP = 2;

// character in lower case if it is an ASCII capital, whatever the locale; otherwise unchanged.
char ascii_lower(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

// character in upper case if it is an ASCII small letter, whatever the locale; otherwise
// unchanged.
char ascii_upper(char character)
{
    if (character >= 'a' && character <= 'z') {
        return static_cast<char>(character - 'a' + 'A');
    }
    return character;
}

// Whether two ASCII strings are equal, ignoring case.
bool equals_ignoring_ascii_case(std::string_view first, std::string_view second)
{
    const auto same_letter = [](char first_character, char second_character) -> bool {
        return ascii_lower(first_character) == ascii_lower(second_character);
    };
    return first.size() == second.size()
        && std::equal(first.begin(), first.end(), second.begin(), same_letter);
}

// Appends standard's menu label to out_menu: its name with the menu letter in brackets and upper
// case, such as "Mys[T]ic", or the bracketed letter before the name when the name lacks it.
void append_menu_label(const prof_type& standard, std::string& out_menu)
{
    const char upper_letter = ascii_upper(standard.letter);
    const std::string_view name = standard.name;
    const auto is_menu_letter = [upper_letter](char name_character) -> bool {
        return ascii_upper(name_character) == upper_letter;
    };
    const auto letter_iterator = std::find_if(name.begin(), name.end(), is_menu_letter);

    if (letter_iterator == name.end()) {
        out_menu += '[';
        out_menu += upper_letter;
        out_menu += "] ";
        out_menu.append(name);
        return;
    }

    const std::size_t letter_position = static_cast<std::size_t>(letter_iterator - name.begin());
    out_menu.append(name.substr(0, letter_position));
    out_menu += '[';
    out_menu += upper_letter;
    out_menu += ']';
    out_menu.append(name.substr(letter_position + 1));
}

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

CreationPoints::CreationPoints(const Split& split)
    : split(split)
{
}

CreationPoints CreationPoints::from_standard_class(const prof_type& standard_class_entry)
{
    Split split {};
    std::copy(std::begin(standard_class_entry.Class_points),
        std::end(standard_class_entry.Class_points), split.begin());
    return CreationPoints(split);
}

std::optional<CreationPoints> CreationPoints::standard_class(char letter)
{
    const prof_type* const classes_begin = std::begin(STANDARD_CLASSES);
    const prof_type* const classes_end = std::end(STANDARD_CLASSES);
    const prof_type* const found = std::find_if(classes_begin, classes_end,
        [letter](const prof_type& standard) -> bool { return standard.letter == letter; });
    if (found == classes_end) {
        return std::nullopt;
    }
    return from_standard_class(*found);
}

std::optional<CreationPoints> CreationPoints::standard_class_named(std::string_view name)
{
    const prof_type* const classes_begin = std::begin(STANDARD_CLASSES);
    const prof_type* const classes_end = std::end(STANDARD_CLASSES);
    const prof_type* const found = std::find_if(classes_begin, classes_end,
        [name](const prof_type& standard) -> bool {
            return equals_ignoring_ascii_case(standard.name, name);
        });
    if (found == classes_end) {
        return std::nullopt;
    }
    return from_standard_class(*found);
}

std::optional<CreationPoints> CreationPoints::custom(const Split& split, std::string& out_error_message)
{
    int total_points = 0;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        const int profession_points = split[profession];
        if (profession_points < 0) {
            out_error_message = "Profession points cannot be negative.";
            return std::nullopt;
        }
        // One profession over the budget already decides the answer, and checking it first keeps
        // the running total from overflowing on huge values.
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
    return CreationPoints(checked_split);
}

std::optional<CreationPoints> CreationPoints::from_character(const char_data& character, std::string& out_error_message)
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
    return custom(split, out_error_message);
}

int CreationPoints::points(int profession) const
{
    if (profession < PROF_MAGE || profession > PROF_WARRIOR) {
        log_failure(__func__, "profession " + std::to_string(profession) + " is not one of the four.");
        return 0;
    }
    return split[profession];
}

int CreationPoints::total() const
{
    int total_points = 0;
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        total_points += split[profession];
    }
    return total_points;
}

void CreationPoints::apply_to(char_data& character) const
{
    if (character.profs == nullptr) {
        log_failure(__func__, "the character has no profession data.");
        return;
    }

    std::copy(split.begin(), split.end(), std::begin(character.profs->prof_coof));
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

std::string standard_class_menu()
{
    std::string menu;
    int column = 0;
    for (const prof_type& standard : STANDARD_CLASSES) {
        if (column == 0) {
            menu.append(CLASS_MENU_INDENT);
        }

        const std::size_t label_start = menu.size();
        append_menu_label(standard, menu);
        ++column;

        if (column == CLASS_MENU_COLUMNS) {
            menu += "\r\n";
            column = 0;
            continue;
        }
        const std::size_t label_width = menu.size() - label_start;
        std::size_t gap = CLASS_MENU_MIN_GAP;
        if (label_width + CLASS_MENU_MIN_GAP <= CLASS_MENU_COLUMN_WIDTH) {
            gap = CLASS_MENU_COLUMN_WIDTH - label_width;
        }
        menu.append(gap, ' ');
    }

    // The last row, when it is not full, ends after its last name.
    if (column != 0) {
        const std::size_t last_label_end = menu.find_last_not_of(' ') + 1;
        menu.erase(last_label_end);
        menu += "\r\n";
    }
    return menu;
}

std::optional<std::string_view> standard_class_name(const char_data& character)
{
    if (character.profs == nullptr) {
        log_failure(__func__, "the character has no profession data.");
        return std::nullopt;
    }

    const int* const character_points = character.profs->prof_coof;
    const auto matches_character = [character_points](const prof_type& standard) -> bool {
        return std::equal(std::begin(standard.Class_points) + PROF_MAGE,
            std::end(standard.Class_points), character_points + PROF_MAGE);
    };
    const prof_type* const classes_end = std::end(STANDARD_CLASSES);
    const prof_type* const found
        = std::find_if(std::begin(STANDARD_CLASSES), classes_end, matches_character);
    if (found == classes_end) {
        return std::nullopt;
    }
    return found->name;
}
