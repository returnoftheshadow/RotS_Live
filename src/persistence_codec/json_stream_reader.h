#ifndef ROTS_PERSISTENCE_CODEC_JSON_STREAM_READER_H
#define ROTS_PERSISTENCE_CODEC_JSON_STREAM_READER_H

#include "rots/json/json_text.h"
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace rots::persistence_codec::detail {

// True for JSON document-edge whitespace matching parse_document(): space, tab, LF, and CR.
[[nodiscard]] inline bool is_edge_whitespace(char character) noexcept
{
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}

// Records bit in in_out_seen and returns false if that bit was already set (duplicate member key).
[[nodiscard]] inline bool mark_member_seen(std::uint32_t& in_out_seen, std::uint32_t bit) noexcept
{
    if ((in_out_seen & bit) != 0u) {
        return false;
    }

    in_out_seen |= bit;
    return true;
}

// Fail-fast streaming JSON reader over a borrowed string_view for known-schema direct decoders.
class JsonStreamReader {
public:
    // Binds this reader to input, which must outlive the reader.
    explicit JsonStreamReader(std::string_view input) noexcept
        : data(input.data())
        , size(input.size())
        , position(0)
    {
    }
    // Reject temporary std::string values at compile time because this reader borrows input bytes.
    explicit JsonStreamReader(std::string&&) = delete;
    explicit JsonStreamReader(const std::string&&) = delete;

    // Current byte offset into the input buffer.
    [[nodiscard]] std::size_t offset() const noexcept { return position; }

    // True once the reader has consumed the entire input buffer.
    [[nodiscard]] bool at_end() const noexcept { return position == size; }

    // Returns the next unread byte without advancing. Precondition: has_more() is true.
    [[nodiscard]] char peek() const noexcept { return data[position]; }

    // True when unread bytes remain.
    [[nodiscard]] bool has_more() const noexcept { return position < size; }

    // Returns a borrowed slice spanning [start_offset, position).
    [[nodiscard]] std::string_view slice_from(std::size_t start_offset) const noexcept
    {
        return std::string_view(data + start_offset, position - start_offset);
    }

    // Advances past document-edge whitespace (' ', '\t', '\n', '\r').
    void skip_edge_whitespace() noexcept
    {
        while (position < size && is_edge_whitespace(data[position])) {
            ++position;
        }
    }

    // Advances past between-token JSON whitespace accepted by JsonReader.
    void skip_whitespace() noexcept
    {
        while (position < size && json::is_json_whitespace(data[position])) {
            ++position;
        }
    }

    // Consumes expected at the current offset; returns false without advancing otherwise.
    [[nodiscard]] bool consume(char expected) noexcept
    {
        if (position >= size || data[position] != expected) {
            return false;
        }

        ++position;
        return true;
    }

    // Reads a string literal with no escapes as a view into the input. Returns false on any
    // escape, control byte, or missing quote.
    [[nodiscard]] bool parse_plain_string_view(std::string_view& out_view) noexcept
    {
        if (position >= size || data[position] != '"') {
            return false;
        }

        const std::size_t start = position + 1;
        std::size_t scan = start;
        while (scan < size) {
            const char character = data[scan];
            if (character == '"') {
                out_view = std::string_view(data + start, scan - start);
                position = scan + 1;
                return true;
            }

            if (character == '\\' || static_cast<unsigned char>(character) < 0x20) {
                return false;
            }

            ++scan;
        }

        return false;
    }

    // Reads a JSON string literal into out_text. Returns false on invalid syntax or \u0000.
    [[nodiscard]] bool parse_string(std::string& out_text)
    {
        return json::parse_json_string(
            data, size, position, out_text, json::NullEscapePolicy::REJECT);
    }

    // Reads JSON literal true or false into out_value.
    [[nodiscard]] bool parse_boolean(bool& out_value) noexcept
    {
        if (position + 4 <= size && std::string_view(data + position, 4) == "true") {
            position += 4;
            out_value = true;
            return true;
        }

        if (position + 5 <= size && std::string_view(data + position, 5) == "false") {
            position += 5;
            out_value = false;
            return true;
        }

        return false;
    }

    // Reads a base-10 integer into out_value. Returns false on a leading zero, '-' for an
    // unsigned Integer, or a value outside Integer's range.
    template <class Integer>
    [[nodiscard]] bool parse_integer(Integer& out_value) noexcept
    {
        static_assert(sizeof(Integer) >= 4, "fast decimal parser assumes >= 32-bit integer");
        if (position >= size) {
            return false;
        }

        const std::size_t start = position;
        const bool negative = (data[position] == '-');
        if (negative) {
            if constexpr (std::is_unsigned_v<Integer>) {
                return false;
            }

            ++position;
        }

        const std::size_t digit_start = position;
        if (position >= size || !json::is_ascii_digit(data[position])) {
            return false;
        }

        std::uint64_t accumulator = 0;
        while (position < size && json::is_ascii_digit(data[position])) {
            accumulator = accumulator * 10u + static_cast<std::uint64_t>(data[position] - '0');
            ++position;
        }

        const std::size_t digit_count = position - digit_start;
        if (digit_count > 1 && data[digit_start] == '0') {
            return false;
        }

        // Nine decimal digits cannot overflow a signed or unsigned 32-bit integer.
        if (digit_count <= 9) {
            if constexpr (std::is_signed_v<Integer>) {
                if (negative) {
                    out_value = static_cast<Integer>(-static_cast<std::int64_t>(accumulator));
                } else {
                    out_value = static_cast<Integer>(accumulator);
                }
            } else {
                out_value = static_cast<Integer>(accumulator);
            }

            return true;
        }

        Integer parsed = 0;
        const auto converted = std::from_chars(data + start, data + position, parsed);
        if (converted.ec != std::errc() || converted.ptr != data + position) {
            return false;
        }

        out_value = parsed;
        return true;
    }

    // Parses a JSON object and calls on_member(key_view) positioned at each member's value.
    // Returns false on syntax error, escaped member key, or if on_member returns false.
    template <class MemberFn>
    [[nodiscard]] bool parse_object(MemberFn&& on_member)
    {
        skip_whitespace();
        if (!consume('{')) {
            return false;
        }

        bool first = true;
        while (true) {
            skip_whitespace();
            if (consume('}')) {
                return true;
            }

            if (!first) {
                if (!consume(',')) {
                    return false;
                }

                skip_whitespace();
            }

            std::string_view key_view;
            if (!parse_plain_string_view(key_view)) {
                return false;
            }

            skip_whitespace();
            if (!consume(':')) {
                return false;
            }

            skip_whitespace();
            if (!on_member(key_view)) {
                return false;
            }

            first = false;
        }
    }

    // Parses a JSON array and calls on_element() positioned at each element's value.
    // Returns false on syntax error or if on_element returns false.
    template <class ElementFn>
    [[nodiscard]] bool parse_array(ElementFn&& on_element)
    {
        skip_whitespace();
        if (!consume('[')) {
            return false;
        }

        bool first = true;
        while (true) {
            skip_whitespace();
            if (consume(']')) {
                return true;
            }

            if (!first) {
                if (!consume(',')) {
                    return false;
                }

                skip_whitespace();
            }

            if (!on_element()) {
                return false;
            }

            first = false;
        }
    }

private:
    const char* data; // Borrowed start pointer of the input JSON buffer.
    std::size_t size; // Total byte length of the input JSON buffer.
    std::size_t position; // Current read cursor offset within [0, size].
};

} // namespace rots::persistence_codec::detail

#endif
