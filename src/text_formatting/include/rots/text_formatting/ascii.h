#ifndef ASCII_H
#define ASCII_H

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

// Letter case, whitespace and character tests for ASCII text. Unlike <cctype>, these give the same answer in
// every locale and are defined for every char value, including those negative where char is
// signed.
namespace ascii {

// Whether character is an ASCII letter, 'A' to 'Z' or 'a' to 'z'.
constexpr bool is_alpha(char character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

// Whether character is an ASCII decimal digit, '0' to '9'.
constexpr bool is_digit(char character)
{
    return character >= '0' && character <= '9';
}

// Whether character is ASCII whitespace: a space, tab, line feed, vertical tab, form feed or
// carriage return.
constexpr bool is_space(char character)
{
    return character == ' ' || (character >= '\t' && character <= '\r');
}

// text without the ASCII whitespace at either end. Borrows from text.
constexpr std::string_view trim(std::string_view text)
{
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }

    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

// character in lower case if it is an ASCII capital letter; otherwise character.
constexpr char to_lower(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

// character in upper case if it is an ASCII small letter; otherwise character.
constexpr char to_upper(char character)
{
    if (character >= 'a' && character <= 'z') {
        return static_cast<char>(character - 'a' + 'A');
    }
    return character;
}

// Whether first and second are equal, ignoring ASCII case.
constexpr bool equals_ignoring_case(std::string_view first, std::string_view second)
{
    if (first.size() != second.size()) {
        return false;
    }

    for (std::size_t character_index = 0; character_index < first.size(); ++character_index) {
        if (to_lower(first[character_index]) != to_lower(second[character_index])) {
            return false;
        }
    }
    return true;
}

// Whether text starts with prefix, ignoring ASCII case. An empty prefix starts every text.
constexpr bool starts_with_ignoring_case(std::string_view text, std::string_view prefix)
{
    if (prefix.size() > text.size()) {
        return false;
    }

    const std::string_view text_start = text.substr(0, prefix.size());
    return equals_ignoring_case(text_start, prefix);
}

// Whether text ends with ending, in the same letter case. An empty ending ends every text.
constexpr bool ends_with(std::string_view text, std::string_view ending)
{
    return text.size() >= ending.size() && text.substr(text.size() - ending.size()) == ending;
}

// Whether first sorts before second once both are in lower case. Bytes compare as unsigned char
// and a prefix sorts first, as std::string's operator< orders the lower-case copies.
constexpr bool less_ignoring_case(std::string_view first, std::string_view second)
{
    const std::size_t first_size = first.size();
    const std::size_t second_size = second.size();
    const std::size_t shorter_size = std::min(first_size, second_size);
    for (std::size_t character_index = 0; character_index < shorter_size; ++character_index) {
        const auto first_byte = static_cast<unsigned char>(to_lower(first[character_index]));
        const auto second_byte = static_cast<unsigned char>(to_lower(second[character_index]));
        if (first_byte != second_byte) {
            return first_byte < second_byte;
        }
    }
    return first_size < second_size;
}

// Puts every ASCII capital letter of the null-terminated in_out_text in lower case. in_out_text
// must not be null.
inline void to_lower_in_place(char* in_out_text)
{
    for (; *in_out_text != '\0'; ++in_out_text) {
        *in_out_text = to_lower(*in_out_text);
    }
}

// Puts every ASCII capital letter of in_out_text in lower case.
inline void to_lower_in_place(std::string& in_out_text)
{
    for (char& character : in_out_text) {
        character = to_lower(character);
    }
}

// Puts every ASCII small letter of in_out_text in upper case.
inline void to_upper_in_place(std::string& in_out_text)
{
    for (char& character : in_out_text) {
        character = to_upper(character);
    }
}

// A copy of text with every ASCII capital letter in lower case.
inline std::string to_lower_copy(std::string_view text)
{
    std::string lowered(text);
    to_lower_in_place(lowered);
    return lowered;
}

} // namespace ascii

#endif // ASCII_H
