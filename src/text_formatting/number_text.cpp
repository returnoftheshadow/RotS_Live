#include "rots/text_formatting/number_text.h"

#include <array>
#include <charconv>
#include <limits>

std::string_view ordinal_suffix(int number)
{
    if (number == 11 || number == 12 || number == 13) {
        return "th";
    }

    switch (number % 10) {
    case 1:
        return "st";
    case 2:
        return "nd";
    case 3:
        return "rd";
    default:
        return "th";
    }
}

void append_number(std::string& out_text, int number)
{
    // Room for every digit of any int plus its sign, so std::to_chars cannot run out of space.
    std::array<char, std::numeric_limits<int>::digits10 + 2> digits;
    const std::to_chars_result written
        = std::to_chars(digits.data(), digits.data() + digits.size(), number);

    out_text.append(digits.data(), written.ptr);
}

void append_ordinal(std::string& out_text, int number)
{
    append_number(out_text, number);
    out_text += ordinal_suffix(number);
}

namespace {
// Write nonzero groups from the most significant thousands down.
void append_groups(std::string& text, unsigned int magnitude, unsigned int group)
{
    constexpr std::string_view small[] = {
        "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
        "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"
    };
    constexpr std::string_view tens[] = { "", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety" };
    constexpr std::string_view scale[] = { "", " thousand", " million", " billion" };
    static_assert(std::numeric_limits<unsigned int>::digits <= 32);

    unsigned int remainder = magnitude % 1000;
    if (magnitude >= 1000) {
        append_groups(text, magnitude / 1000, group + 1);
        if (!remainder) {
            return;
        }
        text += ' ';
    }
    if (remainder >= 100) {
        text += small[remainder / 100];
        text += " hundred";
        remainder %= 100;
        if (remainder) {
            text += ' ';
        }
    }
    if (remainder >= 20) {
        text += tens[remainder / 10];
        remainder %= 10;
        if (remainder) {
            text += '-';
        }
    }
    if (remainder || !magnitude) {
        text += small[remainder];
    }
    text += scale[group];
}
}

void append_number_words(std::string& out_text, int number)
{
    auto magnitude = static_cast<unsigned int>(number);
    if (number < 0) {
        out_text += "minus ";
        magnitude = 0u - magnitude;
    }
    append_groups(out_text, magnitude, 0);
}
