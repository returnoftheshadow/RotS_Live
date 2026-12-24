#ifndef ROTS_JSON_JSON_TEXT_H
#define ROTS_JSON_JSON_TEXT_H

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace rots::json {

// Controls whether \u0000 escapes are accepted while decoding JSON strings.
enum class NullEscapePolicy {
    ALLOW, // Decodes \u0000 to a NUL byte.
    REJECT // Fails on \u0000.
};

// Returns true for JSON whitespace characters: space, tab, LF, CR, form feed, and vertical tab.
[[nodiscard]] inline bool is_json_whitespace(char character) noexcept
{
    return std::isspace(static_cast<unsigned char>(character)) != 0;
}

// Returns true for JSON document edge whitespace: space, tab, LF, and CR.
[[nodiscard]] inline bool is_json_edge_whitespace(char character) noexcept
{
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}

// Returns true for ASCII decimal digits '0' through '9'.
[[nodiscard]] inline bool is_ascii_digit(char character) noexcept
{
    return character >= '0' && character <= '9';
}

// Returns the lowercase hex digit for a nibble in [0, 15].
[[nodiscard]] inline char hex_digit(unsigned int nibble) noexcept
{
    if (nibble < 10u) {
        return static_cast<char>('0' + nibble);
    }

    return static_cast<char>('a' + (nibble - 10u));
}

// Decodes one hexadecimal digit into out_nibble. Returns false for any non-hex byte.
[[nodiscard]] inline bool parse_hex_digit(char character, unsigned int& out_nibble) noexcept
{
    if (character >= '0' && character <= '9') {
        out_nibble = static_cast<unsigned int>(character - '0');
        return true;
    }

    if (character >= 'a' && character <= 'f') {
        out_nibble = 10u + static_cast<unsigned int>(character - 'a');
        return true;
    }

    if (character >= 'A' && character <= 'F') {
        out_nibble = 10u + static_cast<unsigned int>(character - 'A');
        return true;
    }

    return false;
}

// Appends the JSON-escaped body of text (without surrounding quotes) to out_text.
inline void append_escaped_json_body(std::string& out_text, std::string_view text)
{
    const char* const source_data = text.data();
    const std::size_t source_size = text.size();
    std::size_t clean_start = 0;
    for (std::size_t index = 0; index < source_size; ++index) {
        const char character = source_data[index];
        if (character != '"' && character != '\\'
            && static_cast<unsigned char>(character) >= 0x20) {
            continue;
        }

        if (index > clean_start) {
            out_text.append(source_data + clean_start, index - clean_start);
        }

        switch (character) {
        case '\\':
            out_text.append("\\\\", 2);
            break;
        case '"':
            out_text.append("\\\"", 2);
            break;
        case '\b':
            out_text.append("\\b", 2);
            break;
        case '\f':
            out_text.append("\\f", 2);
            break;
        case '\n':
            out_text.append("\\n", 2);
            break;
        case '\r':
            out_text.append("\\r", 2);
            break;
        case '\t':
            out_text.append("\\t", 2);
            break;
        default: {
            const auto byte = static_cast<unsigned char>(character);
            const char high_hex = hex_digit((byte >> 4) & 0x0fu);
            const char low_hex = hex_digit(byte & 0x0fu);
            const char escape_sequence[6] = { '\\', 'u', '0', '0', high_hex, low_hex };
            out_text.append(escape_sequence, 6);
            break;
        }
        }

        clean_start = index + 1;
    }

    if (source_size > clean_start) {
        out_text.append(source_data + clean_start, source_size - clean_start);
    }
}

// Appends the JSON-quoted and escaped form of text to out_text.
inline void append_quoted_json(std::string& out_text, std::string_view text)
{
    out_text.push_back('"');
    append_escaped_json_body(out_text, text);
    out_text.push_back('"');
}

// Appends the base-10 representation of value to out_text.
template <class Integer>
inline void append_integer_text(std::string& out_text, Integer value)
{
    // Digit-pair lookup avoids std::to_chars per-call overhead in unoptimized builds.
    static constexpr char DIGIT_PAIRS[] = "00010203040506070809"
                                          "10111213141516171819"
                                          "20212223242526272829"
                                          "30313233343536373839"
                                          "40414243444546474849"
                                          "50515253545556575859"
                                          "60616263646566676869"
                                          "70717273747576777879"
                                          "80818283848586878889"
                                          "90919293949596979899";
    std::uint64_t magnitude = 0;
    bool negative = false;
    if constexpr (std::is_signed_v<Integer>) {
        if (value < 0) {
            negative = true;
            magnitude = static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(value);
        } else {
            magnitude = static_cast<std::uint64_t>(value);
        }
    } else {
        magnitude = static_cast<std::uint64_t>(value);
    }

    if (magnitude < 10u) {
        if (negative) {
            out_text.push_back('-');
        }

        out_text.push_back(static_cast<char>('0' + magnitude));
        return;
    }

    char buffer[24];
    char* write_pos = buffer + sizeof(buffer);
    while (magnitude >= 100u) {
        const auto pair_index = static_cast<std::size_t>((magnitude % 100u) * 2u);
        magnitude /= 100u;
        write_pos -= 2;
        write_pos[0] = DIGIT_PAIRS[pair_index];
        write_pos[1] = DIGIT_PAIRS[pair_index + 1];
    }

    if (magnitude >= 10u) {
        const auto pair_index = static_cast<std::size_t>(magnitude * 2u);
        write_pos -= 2;
        write_pos[0] = DIGIT_PAIRS[pair_index];
        write_pos[1] = DIGIT_PAIRS[pair_index + 1];
    } else {
        *--write_pos = static_cast<char>('0' + magnitude);
    }

    if (negative) {
        *--write_pos = '-';
    }

    out_text.append(write_pos, static_cast<std::size_t>((buffer + sizeof(buffer)) - write_pos));
}

// Parses one JSON string literal beginning at data[in_out_pos] == '"' into out_text and advances
// in_out_pos past the closing quote. Returns false on invalid syntax, control bytes, non-ASCII \u
// escapes, or \u0000 when null_policy is REJECT. out_text contents are unspecified on false.
[[nodiscard]] inline bool parse_json_string(const char* data, std::size_t size,
    std::size_t& in_out_pos, std::string& out_text, NullEscapePolicy null_policy)
{
    if (in_out_pos >= size || data[in_out_pos] != '"') {
        return false;
    }

    ++in_out_pos;
    const std::size_t start = in_out_pos;
    std::size_t scan = in_out_pos;
    while (scan < size) {
        const char character = data[scan];
        if (character == '"') {
            out_text.assign(data + start, scan - start);
            in_out_pos = scan + 1;
            return true;
        }

        if (character == '\\' || static_cast<unsigned char>(character) < 0x20) {
            break;
        }

        ++scan;
    }

    if (scan >= size) {
        return false;
    }

    constexpr std::size_t ESCAPE_GROWTH_HEADROOM = 16;
    out_text.clear();
    out_text.reserve((scan - start) + ESCAPE_GROWTH_HEADROOM);
    out_text.assign(data + start, scan - start);
    in_out_pos = scan;
    while (in_out_pos < size) {
        const char character = data[in_out_pos++];
        if (character == '"') {
            if (null_policy == NullEscapePolicy::REJECT) {
                return out_text.find('\0') == std::string::npos;
            }

            return true;
        }

        if (character == '\\') {
            if (in_out_pos >= size) {
                return false;
            }

            const char escaped = data[in_out_pos++];
            switch (escaped) {
            case '"':
            case '\\':
            case '/':
                out_text.push_back(escaped);
                break;
            case 'b':
                out_text.push_back('\b');
                break;
            case 'f':
                out_text.push_back('\f');
                break;
            case 'n':
                out_text.push_back('\n');
                break;
            case 'r':
                out_text.push_back('\r');
                break;
            case 't':
                out_text.push_back('\t');
                break;
            case 'u': {
                if (in_out_pos + 4 > size) {
                    return false;
                }

                unsigned int code_point = 0;
                for (int digit_index = 0; digit_index < 4; ++digit_index) {
                    unsigned int nibble = 0;
                    if (!parse_hex_digit(data[in_out_pos + digit_index], nibble)) {
                        return false;
                    }

                    code_point = (code_point << 4) | nibble;
                }

                in_out_pos += 4;
                if (code_point > 0x7fu
                    || (null_policy == NullEscapePolicy::REJECT && code_point == 0u)) {
                    return false;
                }

                out_text.push_back(static_cast<char>(code_point));
                break;
            }
            default:
                return false;
            }
        } else {
            if (static_cast<unsigned char>(character) < 0x20) {
                return false;
            }

            out_text.push_back(character);
        }
    }

    return false;
}

} // namespace rots::json

#endif
