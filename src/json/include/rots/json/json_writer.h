#ifndef ROTS_JSON_JSON_WRITER_H
#define ROTS_JSON_JSON_WRITER_H

#include "rots/json/json_text.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace rots::json {

// Accumulates compact JSON text in one owned buffer. Callers append fragments in document order,
// then take the finished text once.
class JsonWriter {
public:
    // Reserves reserve_hint bytes for the text, which may still grow past it.
    explicit JsonWriter(std::size_t reserve_hint) { m_out.reserve(reserve_hint); }

    // Appends a null-terminated string verbatim. text must not be null.
    void raw(const char* text) { m_out.append(text); }

    // Appends a single character verbatim.
    void raw(char character) { m_out.push_back(character); }

    // Appends fragment verbatim; escape string values first with append_escaped_json_string.
    void raw(const std::string& fragment) { m_out.append(fragment); }

    // Appends fragment verbatim without escaping.
    void raw(std::string_view fragment) { m_out.append(fragment.data(), fragment.size()); }

    // Appends a fixed string literal token without its null terminator.
    template <std::size_t Length> void literal(const char (&text)[Length])
    {
        m_out.append(text, Length - 1);
    }

    // Appends an object key and colon. Precondition: name requires no JSON escaping.
    void key(std::string_view name)
    {
        raw('"');
        raw(name);
        literal("\":");
    }

    // Appends text as a JSON-quoted and escaped string.
    void quoted(std::string_view text) { append_quoted_json(m_out, text); }

    // Appends value as decimal text. Accepts any integer type up to 64 bits except bool.
    template <class IntT> void number(IntT value)
    {
        static_assert(std::is_integral_v<IntT> && !std::is_same_v<IntT, bool> && sizeof(IntT) <= 8,
            "The decimal buffer holds signed and unsigned integers up to 64 bits");
        append_integer_text(m_out, value);
    }

    // Alias for number(), appending value as canonical base-10 decimal text.
    template <class Integer> void integer(Integer value) { number(value); }

    // Appends JSON literal true or false.
    void boolean(bool value)
    {
        if (value) {
            m_out.append("true", 4);
        } else {
            m_out.append("false", 5);
        }
    }

    // Appends a JSON array of escaped strings in vector order.
    void string_list(const std::vector<std::string>& values)
    {
        raw('[');
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (index != 0) {
                raw(',');
            }

            quoted(values[index]);
        }

        raw(']');
    }

    // The text so far, for helpers that append to a std::string. Valid while this writer lives.
    std::string& buffer() { return m_out; }

    // Moves the finished text out. Call once, after the last append.
    std::string take() { return std::move(m_out); }

private:
    std::string m_out; // Accumulated JSON output text.
};

} // namespace rots::json

#endif
