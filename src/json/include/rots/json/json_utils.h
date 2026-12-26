#ifndef ROTS_JSON_JSON_UTILS_H
#define ROTS_JSON_JSON_UTILS_H

// Streaming reader and string escaping for the server's restricted JSON subset.

#include "rots/outcome/outcome.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::json {

// Classification of a JSON parsing or callback failure.
enum class JsonErrorCode {
    INVALID_ARGUMENT, // Caller supplied an empty parser callback.
    SYNTAX_ERROR, // Input is malformed, truncated, or uses unsupported syntax.
    TYPE_MISMATCH, // Token does not match the requested JSON value type.
    OVERFLOW_ERROR, // Integer value does not fit in the requested target type.
    CALLBACK_FAILED // Caller-supplied property or element callback reported failure.
};

// Error code and diagnostic description returned by a failed JsonReader operation.
struct JsonError {
    // Failure category for programmatic handling.
    JsonErrorCode code = JsonErrorCode::SYNTAX_ERROR;
    // Human-readable diagnostic describing the failure.
    std::string message;
};

// Result of a JsonReader parse operation producing a typed value.
template <class Value>
using JsonResult = outcome::Outcome<Value, JsonError>;

// Result of a JsonReader parse or skip operation that produces no payload on success.
using JsonStatus = outcome::Outcome<std::monostate, JsonError>;

// Builds a successful JsonStatus with no payload.
inline JsonStatus json_ok()
{
    return JsonStatus::success(std::monostate { });
}

// Builds a CALLBACK_FAILED JsonStatus carrying message.
inline JsonStatus callback_failure(std::string_view message)
{
    return JsonStatus::failure(JsonError { JsonErrorCode::CALLBACK_FAILED, std::string(message) });
}

// Reports status through a bool result and an optional message, for functions whose callers expect
// those. Returns true for success. out_message may be null; otherwise it receives the error's
// message, or is emptied on success.
inline bool report_status(const JsonStatus& status, std::string* out_message)
{
    if (out_message != nullptr) {
        *out_message = status ? std::string() : status.error()->message;
    }

    return static_cast<bool>(status);
}

// Copies the parsed value into out_value and returns success, or forwards the parse error.
template <class Value>
inline JsonStatus assign_parsed(const JsonResult<Value>& parsed, Value& out_value)
{
    if (!parsed) {
        return JsonStatus::failure(*parsed.error());
    }
    out_value = *parsed.value();
    return json_ok();
}

// Escapes quotes, backslashes, and control characters (< 0x20) for JSON string content.
// Returns the escaped body without surrounding quotes.
[[nodiscard]] std::string escape_json_string(std::string_view value);

// Streaming JSON reader over a caller-owned text buffer.
// Parses objects, arrays, ASCII-escaped strings, booleans, and base-10 integers, returning
// JsonResult<T> or JsonStatus outcomes on success or failure.
class JsonReader {
public:
    // Callback invoked per object entry (key, reader); must consume the value and return a status.
    using ObjectPropertyParser = std::function<JsonStatus(std::string_view, JsonReader&)>;
    // Callback invoked per array element (reader); must consume the element and return a status.
    using ArrayValueParser = std::function<JsonStatus(JsonReader&)>;

    // Binds the reader to input starting at byte offset 0; input must outlive this reader.
    explicit JsonReader(std::string_view input);
    // Rejects temporary std::string arguments so the non-owning input view cannot dangle.
    explicit JsonReader(std::string&&) = delete;
    explicit JsonReader(const std::string&&) = delete;

    // Parses one top-level JSON object and fails if non-whitespace characters follow it.
    JsonStatus parse_root_object(const ObjectPropertyParser& property_parser);
    // Skips leading whitespace and parses a '{ ... }' object via property_parser.
    JsonStatus parse_object(const ObjectPropertyParser& property_parser);
    // Parses a '[ ... ]' array starting at the current cursor via value_parser.
    JsonStatus parse_array(const ArrayValueParser& value_parser);
    // Parses a quoted JSON string (\u0000-\u007f escapes; raw bytes >= 0x80 pass through verbatim).
    JsonResult<std::string> parse_string();
    // Parses literal 'true' or 'false' at the current cursor.
    JsonResult<bool> parse_bool();
    // Parses a base-10 signed integer fitting in int; leaves the cursor unchanged on failure.
    JsonResult<int> parse_integer();
    // Parses a base-10 signed integer fitting in long; leaves the cursor unchanged on failure.
    JsonResult<long> parse_long();
    // Parses a base-10 signed integer fitting in int64_t; leaves the cursor unchanged on failure.
    JsonResult<std::int64_t> parse_int64();
    // Parses an unsigned base-10 integer; overflow or a sign leaves the cursor unchanged.
    JsonResult<std::uint64_t> parse_uint64();
    // Each read_into parses the value at the cursor into out_value, using the parse method for that
    // type, so the variable's type sets which JSON type and integer range are accepted. A failure
    // returns that method's error and leaves out_value unchanged.
    JsonStatus read_into(std::string& out_value);
    JsonStatus read_into(bool& out_value);
    JsonStatus read_into(int& out_value);
    JsonStatus read_into(long& out_value);
    // Takes std::int64_t wherever that type is not long.
    JsonStatus read_into(long long& out_value);
    JsonStatus read_into(std::uint64_t& out_value);
    JsonStatus read_into(std::vector<std::string>& out_value);
    // Returns the unconsumed suffix of the input buffer.
    [[nodiscard]] std::string_view remaining() const { return input_text.substr(position); }
    // Parses a JSON array of strings into a vector.
    JsonResult<std::vector<std::string>> parse_string_array();
    // Skips whitespace and discards one supported JSON value (strings, objects, arrays, booleans,
    // or signed 64-bit integers). A fractional or exponent suffix after an integer is left
    // unconsumed (e.g. on "1.5", consumes "1", succeeds, and leaves ".5"). Returns an error on
    // unsupported tokens or EOF.
    JsonStatus skip_value();

private:
    // Parses the key-value entries and closing '}' of an object whose '{' was already consumed.
    JsonStatus parse_object_body(const ObjectPropertyParser& property_parser);
    // Advances past expected if it is the next character; returns false otherwise.
    bool consume(char expected);
    // Advances past literal if it matches at the current cursor; returns false otherwise.
    bool match_literal(const char* literal);
    void skip_whitespace();
    bool is_at_end() const;

    // Immutable view of the JSON text being parsed; caller-owned and must outlive this reader.
    std::string_view input_text;
    // Byte offset into input_text of the next unconsumed character.
    std::size_t position = 0;
};

} // namespace rots::json

#endif
