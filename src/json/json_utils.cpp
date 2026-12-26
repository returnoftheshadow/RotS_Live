#include "rots/json/json_utils.h"
#include "rots/json/json_text.h"

#include <charconv>
#include <cstddef>
#include <cstring>
#include <limits>
#include <utility>

namespace rots::json {
namespace {

    // Builds a failed JsonStatus carrying code and message.
    JsonStatus status_failure(JsonErrorCode code, std::string_view message)
    {
        return JsonStatus::failure(JsonError { code, std::string(message) });
    }

    // Builds a failed typed JsonResult carrying code and message.
    template <class Value>
    JsonResult<Value> result_failure(JsonErrorCode code, std::string_view message)
    {
        return JsonResult<Value>::failure(JsonError { code, std::string(message) });
    }

    // Scans and converts a base-10 signed integer token at input[in_out_position] via
    // std::from_chars. Advances in_out_position only on success.
    template <class SignedInt>
    JsonResult<SignedInt> parse_signed_token(
        std::string_view input, std::size_t& in_out_position)
    {
        if (in_out_position >= input.size()) {
            return result_failure<SignedInt>(JsonErrorCode::TYPE_MISMATCH, "Expected integer value.");
        }

        std::size_t cursor = in_out_position;
        const std::size_t start = cursor;
        if (input[cursor] == '-') {
            ++cursor;
        }

        if (cursor >= input.size() || !is_ascii_digit(input[cursor])) {
            return result_failure<SignedInt>(JsonErrorCode::TYPE_MISMATCH, "Expected integer value.");
        }

        while (cursor < input.size() && is_ascii_digit(input[cursor])) {
            ++cursor;
        }

        const char* const first = input.data() + start;
        const char* const last = input.data() + cursor;
        SignedInt parsed = 0;
        const std::from_chars_result result = std::from_chars(first, last, parsed, 10);
        if (result.ec == std::errc::result_out_of_range) {
            return result_failure<SignedInt>(
                JsonErrorCode::OVERFLOW_ERROR, "Integer value is out of range.");
        }

        if (result.ec != std::errc { } || result.ptr != last) {
            return result_failure<SignedInt>(JsonErrorCode::SYNTAX_ERROR, "Invalid integer value.");
        }

        in_out_position = cursor;
        return JsonResult<SignedInt>::success(parsed);
    }

} // namespace

std::string escape_json_string(std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size() + 8);
    append_escaped_json_body(escaped, value);
    return escaped;
}

JsonReader::JsonReader(std::string_view input)
    : input_text(input)
{
}

JsonStatus JsonReader::parse_root_object(const ObjectPropertyParser& property_parser)
{
    const JsonStatus object_status = parse_object(property_parser);
    if (!object_status) {
        return object_status;
    }

    skip_whitespace();
    if (!is_at_end()) {
        return status_failure(
            JsonErrorCode::SYNTAX_ERROR, "Unexpected trailing characters after JSON object.");
    }

    return json_ok();
}

JsonStatus JsonReader::parse_object(const ObjectPropertyParser& property_parser)
{
    if (!property_parser) {
        return status_failure(
            JsonErrorCode::INVALID_ARGUMENT, "Property parser callback must not be empty.");
    }

    skip_whitespace();
    if (!consume('{')) {
        return status_failure(JsonErrorCode::TYPE_MISMATCH, "Expected JSON object.");
    }

    return parse_object_body(property_parser);
}

JsonStatus JsonReader::parse_array(const ArrayValueParser& value_parser)
{
    if (!value_parser) {
        return status_failure(
            JsonErrorCode::INVALID_ARGUMENT, "Array value parser callback must not be empty.");
    }

    if (!consume('[')) {
        return status_failure(JsonErrorCode::TYPE_MISMATCH, "Expected array value.");
    }

    bool first_value = true;
    while (true) {
        skip_whitespace();
        if (consume(']')) {
            return json_ok();
        }

        if (!first_value) {
            if (!consume(',')) {
                return status_failure(
                    JsonErrorCode::SYNTAX_ERROR, "Expected ',' between array values.");
            }

            skip_whitespace();
        }

        const JsonStatus element_status = value_parser(*this);
        if (!element_status) {
            return element_status;
        }

        first_value = false;
    }
}

JsonResult<std::string> JsonReader::parse_string()
{
    if (!consume('"')) {
        return result_failure<std::string>(JsonErrorCode::TYPE_MISMATCH, "Expected string value.");
    }

    std::string parsed;
    while (!is_at_end()) {
        const char character = input_text[position++];
        if (character == '"') {
            return JsonResult<std::string>::success(std::move(parsed));
        }

        if (character == '\\') {
            if (is_at_end()) {
                return result_failure<std::string>(JsonErrorCode::SYNTAX_ERROR,
                    "Unexpected end of input in string escape sequence.");
            }

            const char escaped = input_text[position++];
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
                if (position + 4 > input_text.size()) {
                    return result_failure<std::string>(JsonErrorCode::SYNTAX_ERROR,
                        "Incomplete unicode escape sequence in JSON string.");
                }

                unsigned int code_point = 0;
                for (std::size_t index = 0; index < 4; ++index) {
                    unsigned int nibble = 0;
                    if (!parse_hex_digit(input_text[position + index], nibble)) {
                        return result_failure<std::string>(JsonErrorCode::SYNTAX_ERROR,
                            "Invalid unicode escape sequence in JSON string.");
                    }

                    code_point = (code_point << 4) | nibble;
                }

                position += 4;
                if (code_point > 0x7f) {
                    return result_failure<std::string>(JsonErrorCode::SYNTAX_ERROR,
                        "Unsupported unicode escape sequence in JSON string.");
                }

                parsed += static_cast<char>(code_point);
                break;
            }
            default:
                return result_failure<std::string>(
                    JsonErrorCode::SYNTAX_ERROR, "Unsupported escape sequence in JSON string.");
            }
        } else {
            if (static_cast<unsigned char>(character) < 0x20) {
                return result_failure<std::string>(
                    JsonErrorCode::SYNTAX_ERROR, "JSON strings must escape control characters.");
            }

            parsed += character;
        }
    }

    return result_failure<std::string>(JsonErrorCode::SYNTAX_ERROR, "Unterminated JSON string.");
}

JsonResult<bool> JsonReader::parse_bool()
{
    if (match_literal("true")) {
        return JsonResult<bool>::success(true);
    }

    if (match_literal("false")) {
        return JsonResult<bool>::success(false);
    }

    return result_failure<bool>(JsonErrorCode::TYPE_MISMATCH, "Expected boolean value.");
}

JsonResult<int> JsonReader::parse_integer()
{
    const std::size_t saved_position = position;
    const JsonResult<long> parsed = parse_long();
    if (!parsed) {
        return JsonResult<int>::failure(*parsed.error());
    }

    const long value = *parsed.value();
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
        position = saved_position;
        return result_failure<int>(JsonErrorCode::OVERFLOW_ERROR, "Integer value is out of range.");
    }

    return JsonResult<int>::success(static_cast<int>(value));
}

JsonResult<long> JsonReader::parse_long()
{
    return parse_signed_token<long>(input_text, position);
}

JsonResult<std::int64_t> JsonReader::parse_int64()
{
    return parse_signed_token<std::int64_t>(input_text, position);
}

JsonResult<std::uint64_t> JsonReader::parse_uint64()
{
    const std::string_view bytes = remaining();
    if (bytes.empty()) {
        return result_failure<std::uint64_t>(
            JsonErrorCode::TYPE_MISMATCH, "Expected unsigned integer.");
    }

    std::uint64_t parsed = 0;
    const std::from_chars_result result
        = std::from_chars(bytes.data(), bytes.data() + bytes.size(), parsed);
    if (result.ec == std::errc::result_out_of_range) {
        return result_failure<std::uint64_t>(
            JsonErrorCode::OVERFLOW_ERROR, "Invalid unsigned integer.");
    }

    if (result.ec != std::errc { }) {
        return result_failure<std::uint64_t>(
            JsonErrorCode::TYPE_MISMATCH, "Invalid unsigned integer.");
    }

    position += static_cast<std::size_t>(result.ptr - bytes.data());
    return JsonResult<std::uint64_t>::success(parsed);
}

JsonResult<std::vector<std::string>> JsonReader::parse_string_array()
{
    std::vector<std::string> values;
    const auto parse_element = [&values](JsonReader& reader) -> JsonStatus {
        const JsonResult<std::string> parsed = reader.parse_string();
        if (!parsed) {
            return JsonStatus::failure(*parsed.error());
        }

        values.push_back(*parsed.value());
        return json_ok();
    };
    const JsonStatus array_status = parse_array(parse_element);
    if (!array_status) {
        return JsonResult<std::vector<std::string>>::failure(*array_status.error());
    }

    return JsonResult<std::vector<std::string>>::success(std::move(values));
}

JsonStatus JsonReader::read_into(std::string& out_value)
{
    return assign_parsed(parse_string(), out_value);
}

JsonStatus JsonReader::read_into(bool& out_value)
{
    return assign_parsed(parse_bool(), out_value);
}

JsonStatus JsonReader::read_into(int& out_value)
{
    return assign_parsed(parse_integer(), out_value);
}

JsonStatus JsonReader::read_into(long& out_value)
{
    return assign_parsed(parse_long(), out_value);
}

JsonStatus JsonReader::read_into(long long& out_value)
{
    return assign_parsed(parse_signed_token<long long>(input_text, position), out_value);
}

JsonStatus JsonReader::read_into(std::uint64_t& out_value)
{
    return assign_parsed(parse_uint64(), out_value);
}

JsonStatus JsonReader::read_into(std::vector<std::string>& out_value)
{
    return assign_parsed(parse_string_array(), out_value);
}

JsonStatus JsonReader::skip_value()
{
    skip_whitespace();
    if (is_at_end()) {
        return status_failure(JsonErrorCode::SYNTAX_ERROR, "Expected JSON value.");
    }

    const char current = input_text[position];
    if (current == '"') {
        const JsonResult<std::string> ignored = parse_string();
        if (!ignored) {
            return JsonStatus::failure(*ignored.error());
        }
        return json_ok();
    }

    if (current == '{') {
        ++position;
        const auto skip_property = [](std::string_view, JsonReader& reader) -> JsonStatus {
            return reader.skip_value();
        };
        return parse_object_body(skip_property);
    }

    if (current == '[') {
        ++position;
        bool first_value = true;
        while (true) {
            skip_whitespace();
            if (consume(']')) {
                return json_ok();
            }

            if (!first_value) {
                if (!consume(',')) {
                    return status_failure(
                        JsonErrorCode::SYNTAX_ERROR, "Expected ',' between nested array values.");
                }

                skip_whitespace();
            }

            const JsonStatus element_status = skip_value();
            if (!element_status) {
                return element_status;
            }

            first_value = false;
        }
    }

    if (current == 't' || current == 'f') {
        const JsonResult<bool> ignored = parse_bool();
        if (!ignored) {
            return JsonStatus::failure(*ignored.error());
        }
        return json_ok();
    }

    if (current == '-' || is_ascii_digit(current)) {
        const JsonResult<std::int64_t> ignored = parse_int64();
        if (!ignored) {
            return JsonStatus::failure(*ignored.error());
        }
        return json_ok();
    }

    return status_failure(JsonErrorCode::SYNTAX_ERROR, "Unsupported JSON value.");
}

JsonStatus JsonReader::parse_object_body(const ObjectPropertyParser& property_parser)
{
    bool first_property = true;
    while (true) {
        skip_whitespace();

        if (consume('}')) {
            return json_ok();
        }

        if (!first_property) {
            if (!consume(',')) {
                return status_failure(
                    JsonErrorCode::SYNTAX_ERROR, "Expected ',' between object properties.");
            }

            skip_whitespace();
        }

        const JsonResult<std::string> key = parse_string();
        if (!key) {
            return JsonStatus::failure(*key.error());
        }

        skip_whitespace();
        if (!consume(':')) {
            return status_failure(JsonErrorCode::SYNTAX_ERROR, "Expected ':' after object key.");
        }

        skip_whitespace();
        const JsonStatus property_status = property_parser(*key.value(), *this);
        if (!property_status) {
            return property_status;
        }

        first_property = false;
    }
}

bool JsonReader::consume(char expected)
{
    if (position >= input_text.size() || input_text[position] != expected) {
        return false;
    }

    ++position;
    return true;
}

bool JsonReader::match_literal(const char* literal)
{
    const std::size_t literal_length = std::strlen(literal);
    if (input_text.compare(position, literal_length, literal) != 0) {
        return false;
    }

    position += literal_length;
    return true;
}

void JsonReader::skip_whitespace()
{
    while (position < input_text.size() && is_json_whitespace(input_text[position])) {
        ++position;
    }
}

bool JsonReader::is_at_end() const
{
    return position >= input_text.size();
}

} // namespace rots::json
