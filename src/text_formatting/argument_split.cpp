#include "rots/text_formatting/argument_split.h"
#include "rots/text_formatting/ascii.h"

#include <cctype>
#include <cstring>
#include <limits>

int get_number(char** in_out_name)
{
    char* separator = std::strchr(*in_out_name, '.');
    if (separator == nullptr) {
        return 1;
    }
    *separator = '\0';

    // A number too large for int counts as the largest int; the scan goes on so a later non-digit
    // still gives 0.
    constexpr int MAXIMUM = std::numeric_limits<int>::max();
    int ordinal = 0;
    for (const char* digit = *in_out_name; *digit != '\0'; ++digit) {
        if (!ascii::is_digit(*digit)) {
            ordinal = 0;
            break;
        }

        const int value = *digit - '0';
        if (ordinal > (MAXIMUM - value) / 10) {
            ordinal = MAXIMUM;
        } else {
            ordinal = ordinal * 10 + value;
        }
    }

    ++separator;
    const std::size_t keyword_size = std::strlen(separator) + 1;
    std::memmove(*in_out_name, separator, keyword_size);
    return ordinal;
}

int find_all_dots(char* in_out_argument)
{
    if (std::strcmp(in_out_argument, "all") == 0) {
        return FIND_ALL;
    }

    constexpr std::string_view PREFIX = "all.";
    if (std::strncmp(in_out_argument, PREFIX.data(), PREFIX.size()) != 0) {
        return FIND_INDIV;
    }
    const char* keyword = in_out_argument + PREFIX.size();
    const std::size_t keyword_size = std::strlen(keyword) + 1;
    std::memmove(in_out_argument, keyword, keyword_size);
    return FIND_ALLDOT;
}

bool is_fill_word(std::string_view word)
{
    constexpr std::string_view FILLERS[] = { "in", "from", "with", "the", "on", "at", "to" };
    for (const std::string_view filler : FILLERS) {
        if (ascii::equals_ignoring_case(word, filler)) {
            return true;
        }
    }
    return false;
}

int fill_word(char* in_out_word)
{
    ascii::to_lower_in_place(in_out_word);
    if (is_fill_word(in_out_word)) {
        return 1;
    }
    return 0;
}

// one_argument() has its own loop because it writes to the caller's buffer as it reads, which
// decides the result when that buffer overlaps the text. A test runs both over the same lines.
std::string take_next_word(std::string_view& in_out_text)
{
    std::string word;
    do {
        word.clear();
        while (!in_out_text.empty() && ascii::is_space(in_out_text.front())) {
            in_out_text.remove_prefix(1);
        }

        if (!in_out_text.empty() && in_out_text.front() == '\'') {
            in_out_text.remove_prefix(1);
            return word;
        }

        while (!in_out_text.empty() && static_cast<unsigned char>(in_out_text.front()) > ' ') {
            const char lowered = ascii::to_lower(in_out_text.front());
            word.push_back(lowered);
            in_out_text.remove_prefix(1);
        }
    } while (is_fill_word(word));
    return word;
}

namespace {
const char* skip_whitespace(const char* text)
{
    while (std::isspace(static_cast<unsigned char>(*text))) {
        ++text;
    }
    return text;
}

// Copies text into out_word in lower case, up to the first space or control character, and
// terminates it. Returns that character's position in text.
const char* copy_word(const char* text, char* out_word)
{
    while (static_cast<unsigned char>(*text) > ' ') {
        *out_word++ = ascii::to_lower(*text++);
    }
    *out_word = '\0';
    return text;
}
} // namespace

char* one_argument(char* argument, char* out_word)
{
    const char* cursor = argument;
    do {
        cursor = skip_whitespace(cursor);
        if (*cursor == '\'') {
            // Only the opening quote is consumed by this parser.
            out_word[0] = '\0';
            out_word[1] = '\0';
            ++cursor;
        } else {
            cursor = copy_word(cursor, out_word);
        }
    } while (fill_word(out_word));
    // Rebuilds a writable pointer from the const cursor.
    return argument + (cursor - argument);
}

void argument_split_2(const char* argument, char* out_first, char* out_second)
{
    char* outputs[] = { out_first, out_second };
    for (char* word : outputs) {
        while (*argument == ' ') {
            ++argument;
        }
        argument = copy_word(argument, word);
    }
}

void argument_interpreter(const char* argument, char* out_first, char* out_second)
{
    char* outputs[] = { out_first, out_second };
    for (char* word : outputs) {
        do {
            while (*argument == ' ') {
                ++argument;
            }
            argument = copy_word(argument, word);
        } while (fill_word(word));
    }
}

void half_chop(const char* text, char* out_first, char* out_rest)
{
    text = skip_whitespace(text);
    if (*text == '\'') {
        ++text;
        while (*text != '\0' && *text != '\'') {
            *out_first++ = *text++;
        }

        if (*text != '\0') {
            ++text;
        }
    } else {
        while (*text != '\0' && !std::isspace(static_cast<unsigned char>(*text))) {
            *out_first++ = *text++;
        }
    }
    *out_first = '\0';
    text = skip_whitespace(text);
    const std::size_t rest_size = std::strlen(text) + 1;
    std::memmove(out_rest, text, rest_size);
}
