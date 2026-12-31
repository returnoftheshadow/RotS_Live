#include "class_menu.h"

#include "rots/text_formatting/ascii.h"
#include "standard_classes.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace {

// The class menu's layout: classes per row, the indent before each row and the width of each
// column but the last. A label too wide to leave CLASS_MENU_MIN_GAP spaces in its column still
// gets CLASS_MENU_MIN_GAP spaces after it.
constexpr int CLASS_MENU_COLUMNS = 4;
constexpr std::string_view CLASS_MENU_INDENT = "  ";
constexpr std::size_t CLASS_MENU_COLUMN_WIDTH = 13;
constexpr std::size_t CLASS_MENU_MIN_GAP = 2;

// Appends standard_class's menu label to out_menu: its name with the menu letter in brackets and
// upper case, such as "Mys[T]ic", or the bracketed letter before the name when the name lacks it.
void append_menu_label(const StandardClass& standard_class, std::string& out_menu)
{
    const char upper_letter = ascii::to_upper(standard_class.letter);
    const std::string_view name = standard_class.name;
    const auto is_menu_letter = [upper_letter](char name_character) -> bool {
        return ascii::to_upper(name_character) == upper_letter;
    };
    const auto name_begin = name.begin();
    const auto name_end = name.end();
    const auto letter_iterator = std::find_if(name_begin, name_end, is_menu_letter);

    if (letter_iterator == name_end) {
        out_menu += '[';
        out_menu += upper_letter;
        out_menu += "] ";
        out_menu.append(name);
        return;
    }

    const std::size_t letter_position = static_cast<std::size_t>(letter_iterator - name_begin);
    const std::string_view before_letter = name.substr(0, letter_position);
    const std::string_view after_letter = name.substr(letter_position + 1);
    out_menu.append(before_letter);
    out_menu += '[';
    out_menu += upper_letter;
    out_menu += ']';
    out_menu.append(after_letter);
}

} // namespace

std::string standard_class_menu()
{
    std::string menu;
    int column = 0;
    const StandardClassList& classes = standard_classes();
    for (const StandardClass& standard_class : classes) {
        if (column == 0) {
            menu.append(CLASS_MENU_INDENT);
        }

        const std::size_t label_start = menu.size();
        append_menu_label(standard_class, menu);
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
