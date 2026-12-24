#ifndef JSON_UTILS_H
#define JSON_UTILS_H

// Streaming reader and string escaping for the server's restricted JSON subset.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::json {

// Escapes quotes, backslashes, and control characters (< 0x20) for JSON string content.
// Returns the escaped body without surrounding quotes.
std::string escape_json_string(const std::string& value);

// Streaming JSON reader over a caller-owned text buffer.
// Parses objects, arrays, ASCII-escaped strings, booleans, and base-10 integers.
// Parse methods return true on success, or false while populating out_error_message when non-null.
class JsonReader {
public:
    // Callback invoked per object entry (key, reader, out_error_message); must consume the value.
    using ObjectPropertyParser = std::function<bool(const std::string&, JsonReader*, std::string*)>;
    // Callback invoked per array element (reader, out_error_message); must consume the element.
    using ArrayValueParser = std::function<bool(JsonReader*, std::string*)>;

    // Binds the reader to input starting at byte offset 0; input must outlive this reader.
    explicit JsonReader(std::string_view input);
    // Rejects temporary std::string arguments so the non-owning input view cannot dangle.
    explicit JsonReader(std::string&&) = delete;
    explicit JsonReader(const std::string&&) = delete;

    // Parses one top-level JSON object and fails if non-whitespace characters follow it.
    bool parse_root_object(const ObjectPropertyParser& property_parser, std::string* out_error_message);
    // Skips leading whitespace and parses a '{ ... }' object via property_parser.
    bool parse_object(const ObjectPropertyParser& property_parser, std::string* out_error_message);
    // Parses a '[ ... ]' array starting at the current cursor via value_parser.
    bool parse_array(const ArrayValueParser& value_parser, std::string* out_error_message);
    // Parses a quoted JSON string (\u0000-\u007f escapes; raw bytes >= 0x80 pass through verbatim)
    // into *out_value; fails if out_value is null.
    bool parse_string(std::string* out_value, std::string* out_error_message);
    // Parses literal 'true' or 'false' at the current cursor into *out_value; fails if out_value is null.
    bool parse_bool(bool* out_value, std::string* out_error_message);
    // Parses a base-10 signed integer fitting in int into *out_value; fails if out_value is null.
    bool parse_integer(int* out_value, std::string* out_error_message);
    // Parses a base-10 signed integer fitting in long into *out_value; fails if out_value is null.
    bool parse_long(long* out_value, std::string* out_error_message);
    // Parses a base-10 signed integer fitting in int64_t into *out_value; fails if out_value is
    // null, leaving cursor and *out_value unchanged on failure.
    bool parse_int64(std::int64_t* out_value, std::string* out_error_message);
    // Parses an unsigned base-10 integer into *out_value; overflow or a sign leaves the cursor
    // and *out_value unchanged.
    bool parse_uint64(std::uint64_t* out_value, std::string* out_error_message);
    // Returns the unconsumed suffix of the input buffer.
    [[nodiscard]] std::string_view remaining() const { return m_input.substr(m_position); }
    // Clears *out_values and parses a JSON array of strings into it; fails if out_values is null.
    bool parse_string_array(std::vector<std::string>* out_values, std::string* out_error_message);
    // Skips whitespace and discards one supported JSON value (strings, objects, arrays, booleans,
    // or signed 64-bit integers). Numbers parse as integers only, leaving any fractional or
    // exponent suffix unconsumed (for example, on "1.5" it consumes "1", returns true, and leaves
    // ".5"). Returns false on unsupported tokens (including null) or EOF.
    bool skip_value(std::string* out_error_message);

private:
    // Parses the key-value entries and closing '}' of an object whose '{' was already consumed.
    bool parse_object_body(const ObjectPropertyParser& property_parser, std::string* out_error_message);
    // Advances past expected if it is the next character; returns false otherwise.
    bool consume(char expected);
    // Advances past literal if it matches at the current cursor; returns false otherwise.
    bool match_literal(const char* literal);
    void skip_whitespace();
    bool is_at_end() const;

    // Immutable view of the JSON text being parsed; caller-owned and must outlive this reader.
    std::string_view m_input;
    // Byte offset into m_input of the next unconsumed character.
    std::size_t m_position = 0;
};

} // namespace rots::json

#endif
