#ifndef JSON_UTILS_H
#define JSON_UTILS_H

// Layer-0 restricted JSON subset (objects, arrays, strings, booleans, base-10 integers; no null or
// floating point). Use JsonReader for general callback parsing, JsonReaderV2 for lower-allocation
// v2 character parsing, JsonWriter for compact output, and json_text.h for shared text helpers.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::json {

// Escapes quotes, backslashes, and control characters (< 0x20) for JSON string content.
// Returns the escaped body without surrounding quotes.
std::string escape_json_string(const std::string& value);

// Appends the JSON-escaped form of value to out without surrounding quotes, matching
// escape_json_string without allocating a return string.
void append_escaped_json_string(std::string& out, const std::string& value);

// Minimal streaming JSON reader over a caller-owned string buffer.
// - Parse methods return true on success, or false and populate error_message (when non-null).
// - Supports objects, arrays, strings (\u escapes limited to \u0000-\u007f; raw bytes >= 0x80
//   pass through verbatim), booleans, and base-10 integers.
// - Does not support JSON null or floating-point numbers.
class JsonReader {
public:
    // Callback invoked per object entry (key, reader, error_message); must consume the value.
    using ObjectPropertyParser = std::function<bool(const std::string&, JsonReader*, std::string*)>;
    // Callback invoked per array element (reader, error_message); must consume the element.
    using ArrayValueParser = std::function<bool(JsonReader*, std::string*)>;

    // Binds the reader to input starting at byte offset 0; input must outlive this reader.
    explicit JsonReader(std::string_view input);
    // The reader keeps a reference to its input, so a temporary would dangle before the first
    // parse call; refuse it at compile time.
    explicit JsonReader(std::string&&) = delete;
    explicit JsonReader(const std::string&&) = delete;

    // Parses one top-level JSON object and fails if non-whitespace characters follow it.
    bool parse_root_object(const ObjectPropertyParser& property_parser, std::string* error_message);
    // Skips leading whitespace and parses a '{ ... }' object via property_parser.
    bool parse_object(const ObjectPropertyParser& property_parser, std::string* error_message);
    // Parses a '[ ... ]' array starting at the current cursor via value_parser.
    bool parse_array(const ArrayValueParser& value_parser, std::string* error_message);
    // Parses a quoted JSON string at the current cursor into *value (fails if value is null).
    bool parse_string(std::string* value, std::string* error_message);
    // Parses literal 'true' or 'false' at the current cursor into *value (fails if value is null).
    bool parse_bool(bool* value, std::string* error_message);
    // Parses a base-10 signed integer fitting in int into *value (fails if value is null).
    bool parse_integer(int* value, std::string* error_message);
    // Parses a base-10 signed integer fitting in long into *value (fails if value is null).
    bool parse_long(long* value, std::string* error_message);
    // Parses a base-10 signed integer fitting in int64_t into *out_value (fails if out_value is
    // null; leaves cursor and *out_value unchanged on failure).
    bool parse_int64(std::int64_t* out_value, std::string* out_error_message);
    // Parse an unsigned decimal token. Overflow or a sign leaves the cursor and output unchanged.
    bool parse_uint64(std::uint64_t* out_value, std::string* out_error_message);
    // Borrow the unconsumed bytes for token dispatch and source span measurement.
    [[nodiscard]] std::string_view remaining() const { return m_input.substr(m_position); }
    // Clears *values and parses a JSON array of strings into it (fails if values is null).
    bool parse_string_array(std::vector<std::string>* values, std::string* error_message);
    // Skips whitespace and discards one supported JSON value; fails on null, unknown tokens, or
    // EOF (numbers parse as signed 64-bit integers only, leaving any fractional/exponent suffix
    // unconsumed).
    bool skip_value(std::string* error_message);

private:
    bool parse_object_body(const ObjectPropertyParser& property_parser, std::string* error_message);
    bool consume(char expected);
    bool match_literal(const char* literal);
    void skip_whitespace();
    bool is_at_end() const;

    // Immutable view of the JSON text being parsed; caller-owned and must outlive this reader.
    std::string_view m_input;
    // Byte offset into m_input of the next unconsumed character.
    size_t m_position = 0;
};

// Lower-allocation drop-in equivalent of JsonReader used by the v2 character deserializers.
// Keeps the same public contract as JsonReader while staying a separate non-virtual class so
// JsonReader remains an untouched benchmark baseline.
class JsonReaderV2 {
public:
    // Same contract as JsonReader::ObjectPropertyParser.
    using ObjectPropertyParser = std::function<bool(const std::string&, JsonReaderV2*, std::string*)>;
    // Same contract as JsonReader::ArrayValueParser.
    using ArrayValueParser = std::function<bool(JsonReaderV2*, std::string*)>;

    // Same contract as JsonReader::JsonReader.
    explicit JsonReaderV2(std::string_view input);
    // The reader keeps a reference to its input, so a temporary would dangle before the first
    // parse call; refuse it at compile time.
    explicit JsonReaderV2(std::string&&) = delete;
    explicit JsonReaderV2(const std::string&&) = delete;

    // Same contracts as the corresponding JsonReader methods.
    bool parse_root_object(const ObjectPropertyParser& property_parser, std::string* error_message);
    bool parse_object(const ObjectPropertyParser& property_parser, std::string* error_message);
    bool parse_array(const ArrayValueParser& value_parser, std::string* error_message);
    bool parse_string(std::string* value, std::string* error_message);
    bool parse_bool(bool* value, std::string* error_message);
    bool parse_integer(int* value, std::string* error_message);
    bool parse_long(long* value, std::string* error_message);
    bool parse_int64(std::int64_t* out_value, std::string* out_error_message);
    bool parse_string_array(std::vector<std::string>* values, std::string* error_message);
    bool skip_value(std::string* error_message);

private:
    bool parse_object_body(const ObjectPropertyParser& property_parser, std::string* error_message);
    bool consume(char expected);
    bool match_literal(const char* literal, size_t literal_length);
    void skip_whitespace();
    bool is_at_end() const;

    // Immutable view of the JSON text being parsed; caller-owned and must outlive this reader.
    std::string_view m_input;
    // Cursor into m_input of the next unconsumed character; advanced by every consume/parse step.
    size_t m_position = 0;
};

} // namespace rots::json

#endif
