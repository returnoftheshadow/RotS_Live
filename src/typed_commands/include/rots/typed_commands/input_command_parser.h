#ifndef ROTS_TYPED_COMMANDS_INPUT_COMMAND_PARSER_H
#define ROTS_TYPED_COMMANDS_INPUT_COMMAND_PARSER_H

#include <cstddef>
#include <string_view>

namespace rots::typed_commands {

// Splits a typed command line into its parts. Every returned view points into the text passed in.

// What a typed line starts with, after its leading spaces.
enum class typed_line_kind : unsigned char {
    // Nothing after the leading spaces.
    BLANK,
    // A ' that stands for say.
    SAY_SHORTCUT,
    // A ; that stands for wiznet.
    WIZNET_SHORTCUT,
    // A , that stands for emote.
    EMOTE_SHORTCUT,
    // Anything else, including a line that starts with /.
    WORD,
};

// A typed line taken apart by parse_typed_line.
struct typed_line {
    // The line after its leading spaces; the other views lie inside it.
    std::string_view text;
    // For a word line, the command word as typed: from the first character up to the first
    // character that is <= ' ' as an unsigned char. Empty when the line starts with such a
    // character, and for blank and shortcut lines.
    std::string_view command_word;
    // For a word line, everything after command_word, the character that ended it included.
    // For a shortcut line, everything after the shortcut character. Empty for a blank line.
    std::string_view handler_text;
    // The text after the '/' when starts_with_shape_marker is true; empty otherwise.
    std::string_view shape_text;
    // What the line starts with.
    typed_line_kind kind = typed_line_kind::BLANK;
    // True when text starts with '/', the shape shortcut.
    bool starts_with_shape_marker = false;
};

// Takes a typed line apart. Only ' ' counts as a leading space.
[[nodiscard]] typed_line parse_typed_line(std::string_view line);

// find_command_number's answer for an empty command word.
inline constexpr int EMPTY_COMMAND_WORD_NUMBER = 0;
// find_command_number's answer when no command matches.
inline constexpr int UNKNOWN_COMMAND_NUMBER = -1;

namespace input_command_parser_detail {

// find_command_number's search over the name_count names at command_names.
[[nodiscard]] int find_command_number(std::string_view command_word,
    const char* const* command_names, std::size_t name_count);

} // namespace input_command_parser_detail

// The number of the first command, in table order, that command_word is a prefix of, comparing
// command_word with only A-Z lowercased. Numbers count from 1 for the table's first entry.
// Returns EMPTY_COMMAND_WORD_NUMBER for an empty command_word, and UNKNOWN_COMMAND_NUMBER when
// nothing matches.
// command_names holds lowercase names; the search ends at its last entry or at an entry that
// starts with '\n', whichever comes first.
template <std::size_t NAME_COUNT>
[[nodiscard]] int find_command_number(std::string_view command_word,
    const char* const (&command_names)[NAME_COUNT])
{
    return input_command_parser_detail::find_command_number(command_word, command_names, NAME_COUNT);
}

// The word a social is looked up by, read from the start of text the way the game reads a
// command's first argument: whitespace (' ', \t, \n, \v, \f, \r) is skipped; a word ends as
// typed_line::command_word does; and fill words, as is_fill_word() in text_formatting knows them,
// are skipped. The view is as typed; the caller lowercases it. Empty when no
// word follows, or when the word starts with a quote (').
[[nodiscard]] std::string_view read_social_word(std::string_view text);

// The text up to its terminating '\0', or its first max_length characters when no terminator
// comes sooner; reads no further than that. text must not be null; a null text gives an empty
// view.
[[nodiscard]] std::string_view view_terminated_text(const char* text, std::size_t max_length);

} // namespace rots::typed_commands

#endif // ROTS_TYPED_COMMANDS_INPUT_COMMAND_PARSER_H
