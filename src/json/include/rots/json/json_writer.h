#ifndef ROTS_JSON_JSON_WRITER_H
#define ROTS_JSON_JSON_WRITER_H

#include <charconv>
#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>

namespace rots::json {

// Accumulates JSON text in one owned buffer. Callers append fragments in document order, then take
// the finished text once.
class JsonWriter {
public:
    // Reserves reserve_hint bytes for the text, which may still grow past it.
    explicit JsonWriter(std::size_t reserve_hint)
    {
        m_out.reserve(reserve_hint);
    }

    // Appends a terminated string verbatim. literal must not be null.
    void raw(const char* literal)
    {
        m_out.append(literal);
    }

    // Appends a single character verbatim.
    void raw(char character)
    {
        m_out.push_back(character);
    }

    // Appends fragment verbatim; escape string values first with append_escaped_json_string.
    void raw(const std::string& fragment)
    {
        m_out.append(fragment);
    }

    // Appends value as decimal text. Accepts any integer type up to 64 bits except bool.
    template <class IntT>
    void number(IntT value)
    {
        static_assert(std::is_integral_v<IntT> && !std::is_same_v<IntT, bool> && sizeof(IntT) <= 8,
            "The decimal buffer holds signed and unsigned integers up to 64 bits");
        const std::to_chars_result result
            = std::to_chars(m_scratch, m_scratch + sizeof(m_scratch), value);
        m_out.append(m_scratch, result.ptr);
    }

    // The text so far, for helpers that append to a std::string. Valid while this writer lives.
    std::string& buffer()
    {
        return m_out;
    }

    // Moves the finished text out. Call once, after the last append.
    std::string take()
    {
        return std::move(m_out);
    }

private:
    // The JSON text appended so far.
    std::string m_out;
    // Reusable scratch for std::to_chars; 24 bytes covers any 64-bit value plus sign.
    char m_scratch[24];
};

} // namespace rots::json

#endif
