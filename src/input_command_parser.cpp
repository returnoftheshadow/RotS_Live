#include "input_command_parser.h"

#include "server_log.h"

#include <algorithm>
#include <array>
#include <string>

namespace {

// Compared as unsigned so that bytes 0x80 and above stay inside a word, whatever the signedness
// of char.
bool does_end_word(char character)
{
    return static_cast<unsigned char>(character) <= ' ';
}

char lowercase_letter(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

// The characters isspace() accepts in the C locale, which the game never changes.
constexpr std::string_view SOCIAL_WHITESPACE = " \t\n\v\f\r";

// Words skipped before a social's word, as in "smile at bob". The same words as the game's fill
// table in interpre.cpp; a test fails when the two differ.
using namespace std::string_view_literals;
constexpr std::array FILL_WORDS = { "in"sv, "from"sv, "with"sv, "the"sv, "on"sv, "at"sv, "to"sv };

bool equals_lowercased(std::string_view word, std::string_view lowercase_word)
{
    if (word.size() != lowercase_word.size()) {
        return false;
    }
    return std::equal(word.begin(), word.end(), lowercase_word.begin(),
        [](char word_character, char lowercase_character) -> bool {
            return lowercase_letter(word_character) == lowercase_character;
        });
}

bool is_fill_word(std::string_view word)
{
    return std::any_of(FILL_WORDS.begin(), FILL_WORDS.end(),
        [word](std::string_view fill_word) -> bool { return equals_lowercased(word, fill_word); });
}

bool starts_with_lowercased(std::string_view name, std::string_view word)
{
    if (name.size() < word.size()) {
        return false;
    }
    return std::equal(word.begin(), word.end(), name.begin(),
        [](char word_character, char name_character) -> bool {
            return lowercase_letter(word_character) == name_character;
        });
}

} // namespace

typed_line parse_typed_line(std::string_view line)
{
    typed_line parsed;

    const std::size_t first_non_space = line.find_first_not_of(' ');
    if (first_non_space == std::string_view::npos) {
        parsed.text = line.substr(line.size());
        return parsed;
    }
    parsed.text = line.substr(first_non_space);

    const char first_character = parsed.text.front();
    if (first_character == '\'') {
        parsed.kind = typed_line_kind::say_shortcut;
        parsed.handler_text = parsed.text.substr(1);
        return parsed;
    }
    if (first_character == ';') {
        parsed.kind = typed_line_kind::wiznet_shortcut;
        parsed.handler_text = parsed.text.substr(1);
        return parsed;
    }
    if (first_character == ',') {
        parsed.kind = typed_line_kind::emote_shortcut;
        parsed.handler_text = parsed.text.substr(1);
        return parsed;
    }

    parsed.kind = typed_line_kind::word;
    if (first_character == '/') {
        parsed.starts_with_shape_marker = true;
        parsed.shape_text = parsed.text.substr(1);
    }

    const auto word_end = std::find_if(parsed.text.begin(), parsed.text.end(), does_end_word);
    const std::size_t word_length = static_cast<std::size_t>(word_end - parsed.text.begin());
    parsed.command_word = parsed.text.substr(0, word_length);
    parsed.handler_text = parsed.text.substr(word_length);
    return parsed;
}

int input_command_parser_detail::find_command_number(std::string_view command_word,
    const char* const* command_names, std::size_t name_count)
{
    if (command_word.empty()) {
        return EMPTY_COMMAND_WORD_NUMBER;
    }

    for (std::size_t index = 0; index < name_count && command_names[index][0] != '\n'; ++index) {
        if (starts_with_lowercased(command_names[index], command_word)) {
            return static_cast<int>(index) + 1;
        }
    }
    return UNKNOWN_COMMAND_NUMBER;
}

std::string_view view_terminated_text(const char* text, std::size_t max_length)
{
    if (text == nullptr) {
        log((std::string("SYSERR: ") + __func__ + ": called with null text").c_str());
        return {};
    }

    const char* terminator = std::char_traits<char>::find(text, max_length, '\0');
    if (terminator == nullptr) {
        return std::string_view(text, max_length);
    }
    return std::string_view(text, static_cast<std::size_t>(terminator - text));
}

std::string_view read_social_word(std::string_view text)
{
    std::string_view remaining = text;

    for (;;) {
        const std::size_t word_start = remaining.find_first_not_of(SOCIAL_WHITESPACE);
        if (word_start == std::string_view::npos) {
            return remaining.substr(remaining.size());
        }
        remaining.remove_prefix(word_start);

        // A word that starts with a quote reads as empty, as one_argument reads it, so "the 'bob"
        // performs the same social as "the" alone.
        if (remaining.front() == '\'') {
            return remaining.substr(0, 0);
        }

        const auto word_end = std::find_if(remaining.begin(), remaining.end(), does_end_word);
        const std::size_t word_length = static_cast<std::size_t>(word_end - remaining.begin());
        const std::string_view word = remaining.substr(0, word_length);
        if (!is_fill_word(word)) {
            return word;
        }
        remaining.remove_prefix(word_length);
    }
}
