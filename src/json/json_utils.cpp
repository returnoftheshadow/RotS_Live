#include "rots/json/json_utils.h"
#include "rots/json/json_text.h"

#include <charconv>
#include <cstddef>
#include <cstring>
#include <limits>
#include <utility>

namespace rots::json {
namespace {

    void set_error(std::string* out_error_message, std::string_view message)
    {
        if (out_error_message != nullptr) {
            out_error_message->assign(message.data(), message.size());
        }
    }

    // Converts a pre-scanned integer token without copying it. Returns false and sets the error,
    // leaving *out_value unchanged, when token does not fit in long.
    bool convert_long(std::string_view token, long* out_value, std::string* out_error_message)
    {
        const char* const first = token.data();
        const char* const last = first + token.size();
        long parsed = 0;
        const std::from_chars_result result = std::from_chars(first, last, parsed, 10);
        if (result.ec == std::errc::result_out_of_range) {
            set_error(out_error_message, "Integer value is out of range.");
            return false;
        }

        if (result.ec != std::errc() || result.ptr != last) {
            set_error(out_error_message, "Invalid integer value.");
            return false;
        }

        *out_value = parsed;
        return true;
    }

    // Parses a base-10 signed 64-bit integer starting at input[in_out_position] via std::from_chars.
    // Advances in_out_position and writes *out_value only on success.
    bool parse_int64_token(std::string_view input, std::size_t& in_out_position,
        std::int64_t* out_value, std::string* out_error_message)
    {
        if (out_value == nullptr) {
            set_error(out_error_message, "Int64 output parameter must not be null.");
            return false;
        }

        if (in_out_position >= input.size()) {
            set_error(out_error_message, "Expected integer value.");
            return false;
        }

        std::size_t position = in_out_position;
        const std::size_t start = position;
        if (input[position] == '-') {
            ++position;
        }

        if (position >= input.size() || !is_ascii_digit(input[position])) {
            set_error(out_error_message, "Expected integer value.");
            return false;
        }

        while (position < input.size() && is_ascii_digit(input[position])) {
            ++position;
        }

        const char* const first = input.data() + start;
        const char* const last = input.data() + position;
        std::int64_t parsed = 0;
        const std::from_chars_result result = std::from_chars(first, last, parsed, 10);
        if (result.ec == std::errc::result_out_of_range) {
            set_error(out_error_message, "Integer value is out of range.");
            return false;
        }

        if (result.ec != std::errc() || result.ptr != last) {
            set_error(out_error_message, "Invalid integer value.");
            return false;
        }

        in_out_position = position;
        *out_value = parsed;
        return true;
    }

} // namespace

std::string escape_json_string(const std::string& value)
{
    std::string escaped;
    escaped.reserve(value.size() + 8);
    append_escaped_json_body(escaped, value);
    return escaped;
}

JsonReader::JsonReader(std::string_view input)
    : m_input(input)
{
}

bool JsonReader::parse_root_object(const ObjectPropertyParser& property_parser, std::string* out_error_message)
{
    if (!parse_object(property_parser, out_error_message)) {
        return false;
    }

    skip_whitespace();
    if (!is_at_end()) {
        set_error(out_error_message, "Unexpected trailing characters after JSON object.");
        return false;
    }

    return true;
}

bool JsonReader::parse_object(const ObjectPropertyParser& property_parser, std::string* out_error_message)
{
    skip_whitespace();
    if (!consume('{')) {
        set_error(out_error_message, "Expected JSON object.");
        return false;
    }

    return parse_object_body(property_parser, out_error_message);
}

bool JsonReader::parse_array(const ArrayValueParser& value_parser, std::string* out_error_message)
{
    if (!consume('[')) {
        set_error(out_error_message, "Expected array value.");
        return false;
    }

    bool first_value = true;
    while (true) {
        skip_whitespace();
        if (consume(']')) {
            return true;
        }

        if (!first_value) {
            if (!consume(',')) {
                set_error(out_error_message, "Expected ',' between array values.");
                return false;
            }

            skip_whitespace();
        }

        if (!value_parser(this, out_error_message)) {
            return false;
        }

        first_value = false;
    }
}

bool JsonReader::parse_string(std::string* out_value, std::string* out_error_message)
{
    if (out_value == nullptr) {
        set_error(out_error_message, "String output parameter must not be null.");
        return false;
    }

    if (!consume('"')) {
        set_error(out_error_message, "Expected string value.");
        return false;
    }

    std::string parsed;
    while (!is_at_end()) {
        const char character = m_input[m_position++];
        if (character == '"') {
            *out_value = std::move(parsed);
            return true;
        }

        if (character == '\\') {
            if (is_at_end()) {
                set_error(out_error_message, "Unexpected end of input in string escape sequence.");
                return false;
            }

            const char escaped = m_input[m_position++];
            switch (escaped) {
            case '"':
            case '\\':
            case '/':
                parsed += escaped;
                break;
            case 'b':
                parsed += '\b';
                break;
            case 'f':
                parsed += '\f';
                break;
            case 'n':
                parsed += '\n';
                break;
            case 'r':
                parsed += '\r';
                break;
            case 't':
                parsed += '\t';
                break;
            case 'u': {
                if (m_position + 4 > m_input.size()) {
                    set_error(out_error_message, "Incomplete unicode escape sequence in JSON string.");
                    return false;
                }

                unsigned int code_point = 0;
                for (int index = 0; index < 4; ++index) {
                    unsigned int nibble = 0;
                    if (!parse_hex_digit(m_input[m_position + index], nibble)) {
                        set_error(out_error_message, "Invalid unicode escape sequence in JSON string.");
                        return false;
                    }

                    code_point = (code_point << 4) | nibble;
                }

                m_position += 4;
                if (code_point > 0x7f) {
                    set_error(out_error_message, "Unsupported unicode escape sequence in JSON string.");
                    return false;
                }

                parsed += static_cast<char>(code_point);
                break;
            }
            default:
                set_error(out_error_message, "Unsupported escape sequence in JSON string.");
                return false;
            }
        } else {
            if (static_cast<unsigned char>(character) < 0x20) {
                set_error(out_error_message, "JSON strings must escape control characters.");
                return false;
            }

            parsed += character;
        }
    }

    set_error(out_error_message, "Unterminated JSON string.");
    return false;
}

bool JsonReader::parse_bool(bool* out_value, std::string* out_error_message)
{
    if (out_value == nullptr) {
        set_error(out_error_message, "Boolean output parameter must not be null.");
        return false;
    }

    if (match_literal("true")) {
        *out_value = true;
        return true;
    }

    if (match_literal("false")) {
        *out_value = false;
        return true;
    }

    set_error(out_error_message, "Expected boolean value.");
    return false;
}

bool JsonReader::parse_integer(int* out_value, std::string* out_error_message)
{
    if (out_value == nullptr) {
        set_error(out_error_message, "Integer output parameter must not be null.");
        return false;
    }

    long parsed = 0;
    if (!parse_long(&parsed, out_error_message)) {
        return false;
    }

    if (parsed < std::numeric_limits<int>::min() || parsed > std::numeric_limits<int>::max()) {
        set_error(out_error_message, "Integer value is out of range.");
        return false;
    }

    *out_value = static_cast<int>(parsed);
    return true;
}

bool JsonReader::parse_long(long* out_value, std::string* out_error_message)
{
    if (out_value == nullptr) {
        set_error(out_error_message, "Long output parameter must not be null.");
        return false;
    }

    if (is_at_end()) {
        set_error(out_error_message, "Expected integer value.");
        return false;
    }

    const std::size_t start = m_position;
    if (m_input[m_position] == '-') {
        ++m_position;
    }

    if (m_position >= m_input.size() || !is_ascii_digit(m_input[m_position])) {
        set_error(out_error_message, "Expected integer value.");
        return false;
    }

    while (m_position < m_input.size() && is_ascii_digit(m_input[m_position])) {
        ++m_position;
    }

    const std::string_view token = m_input.substr(start, m_position - start);
    return convert_long(token, out_value, out_error_message);
}

bool JsonReader::parse_int64(std::int64_t* out_value, std::string* out_error_message)
{
    return parse_int64_token(m_input, m_position, out_value, out_error_message);
}

bool JsonReader::parse_uint64(std::uint64_t* out_value, std::string* out_error_message)
{
    const std::string_view bytes = remaining();
    if (out_value == nullptr || bytes.empty()) {
        set_error(out_error_message, "Expected unsigned integer.");
        return false;
    }

    std::uint64_t parsed = 0;
    const std::from_chars_result result = std::from_chars(bytes.data(), bytes.data() + bytes.size(), parsed);
    if (result.ec != std::errc { }) {
        set_error(out_error_message, "Invalid unsigned integer.");
        return false;
    }

    m_position += static_cast<std::size_t>(result.ptr - bytes.data());
    *out_value = parsed;
    return true;
}

bool JsonReader::parse_string_array(std::vector<std::string>* out_values, std::string* out_error_message)
{
    if (out_values == nullptr) {
        set_error(out_error_message, "Array output parameter must not be null.");
        return false;
    }

    out_values->clear();
    const auto parse_element = [out_values](JsonReader* reader, std::string* nested_error_message) -> bool {
        std::string value;
        if (!reader->parse_string(&value, nested_error_message)) {
            return false;
        }

        out_values->push_back(std::move(value));
        return true;
    };
    return parse_array(parse_element, out_error_message);
}

bool JsonReader::skip_value(std::string* out_error_message)
{
    skip_whitespace();
    if (is_at_end()) {
        set_error(out_error_message, "Expected JSON value.");
        return false;
    }

    const char current = m_input[m_position];
    if (current == '"') {
        std::string ignored;
        return parse_string(&ignored, out_error_message);
    }

    if (current == '{') {
        ++m_position;
        const auto skip_property = [](const std::string&, JsonReader* reader, std::string* nested_error_message) -> bool {
            return reader->skip_value(nested_error_message);
        };
        return parse_object_body(skip_property, out_error_message);
    }

    if (current == '[') {
        ++m_position;
        bool first_value = true;
        while (true) {
            skip_whitespace();
            if (consume(']')) {
                return true;
            }

            if (!first_value) {
                if (!consume(',')) {
                    set_error(out_error_message, "Expected ',' between nested array values.");
                    return false;
                }

                skip_whitespace();
            }

            if (!skip_value(out_error_message)) {
                return false;
            }

            first_value = false;
        }
    }

    if (current == 't' || current == 'f') {
        bool ignored = false;
        return parse_bool(&ignored, out_error_message);
    }

    if (current == '-' || is_ascii_digit(current)) {
        std::int64_t ignored = 0;
        return parse_int64(&ignored, out_error_message);
    }

    set_error(out_error_message, "Unsupported JSON value.");
    return false;
}

bool JsonReader::parse_object_body(const ObjectPropertyParser& property_parser, std::string* out_error_message)
{
    bool first_property = true;
    while (true) {
        skip_whitespace();

        if (consume('}')) {
            return true;
        }

        if (!first_property) {
            if (!consume(',')) {
                set_error(out_error_message, "Expected ',' between object properties.");
                return false;
            }

            skip_whitespace();
        }

        std::string key;
        if (!parse_string(&key, out_error_message)) {
            return false;
        }

        skip_whitespace();
        if (!consume(':')) {
            set_error(out_error_message, "Expected ':' after object key.");
            return false;
        }

        skip_whitespace();
        if (!property_parser(key, this, out_error_message)) {
            return false;
        }

        first_property = false;
    }
}

bool JsonReader::consume(char expected)
{
    if (m_position >= m_input.size() || m_input[m_position] != expected) {
        return false;
    }

    ++m_position;
    return true;
}

bool JsonReader::match_literal(const char* literal)
{
    const std::size_t literal_length = std::strlen(literal);
    if (m_input.compare(m_position, literal_length, literal) != 0) {
        return false;
    }

    m_position += literal_length;
    return true;
}

void JsonReader::skip_whitespace()
{
    while (m_position < m_input.size() && is_json_whitespace(m_input[m_position])) {
        ++m_position;
    }
}

bool JsonReader::is_at_end() const
{
    return m_position >= m_input.size();
}

} // namespace rots::json
