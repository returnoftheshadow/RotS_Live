#pragma once

#include <charconv>
#include <string>
#include <type_traits>
#include <utility>

namespace rots::json {

// Reusable JSON text accumulator for the v2 serializers: owns the growing output buffer and one
// scratch buffer reused for every integer->text conversion, so a serialize pass does no per-field
// heap churn (v1's ostringstream + .str() double-allocates). One instance per serialize call.
class JsonWriter {
public:
    // reserve_hint pre-sizes the buffer to a typical serialized document so growth reallocs are rare.
    explicit JsonWriter(std::size_t reserve_hint)
    {
        m_out.reserve(reserve_hint);
    }

    // Appends a NUL-terminated literal fragment verbatim (punctuation, field names, bool literals).
    void raw(const char* literal)
    {
        m_out.append(literal);
    }

    // Appends a single character verbatim.
    void raw(char character)
    {
        m_out.push_back(character);
    }

    // Appends a std::string fragment verbatim (no escaping).
    void raw(const std::string& fragment)
    {
        m_out.append(fragment);
    }

    // Appends the decimal text of a signed integer via std::to_chars (locale-free, allocation-free),
    // reusing m_scratch. Templated so int and long share one body; integer overloads only (g++ 9.4).
    template <class IntT>
    void number(IntT value)
    {
        static_assert(std::is_integral_v<IntT> && !std::is_same_v<IntT, bool> && sizeof(IntT) <= 8,
            "The decimal buffer holds signed and unsigned integers up to 64 bits");
        const std::to_chars_result result = std::to_chars(m_scratch, m_scratch + sizeof(m_scratch), value);
        m_out.append(m_scratch, result.ptr);
    }

    // Direct buffer access for in-place escape helpers (append_escaped_json_string).
    std::string& buffer()
    {
        return m_out;
    }

    // Hands the finished buffer to the caller by move (no final whole-buffer copy like v1's .str()).
    std::string take()
    {
        return std::move(m_out);
    }

private:
    // The growing serialized-JSON text; reserved up front, returned by take() at the end.
    std::string m_out;
    // Reusable scratch for std::to_chars; 24 bytes covers any 64-bit value plus sign.
    char m_scratch[24];
};

} // namespace rots::json
