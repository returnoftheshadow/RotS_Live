#ifndef ROTS_PERSISTENCE_CODEC_JSON_WRITER_H
#define ROTS_PERSISTENCE_CODEC_JSON_WRITER_H

#include "json_text.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec::detail {

// Appends compact canonical JSON tokens directly to a caller-owned output string.
class JsonWriter {
public:
    // Bind this writer to target_json, which must outlive the writer.
    explicit JsonWriter(std::string& target_json) noexcept
        : buffer(target_json)
    {
    }

    // Append one literal byte without escaping.
    void raw(char byte) { buffer.push_back(byte); }

    // Append a pre-formatted token slice without escaping.
    void raw(std::string_view text) { buffer.append(text.data(), text.size()); }

    // Append a fixed string literal token without its null terminator.
    template <std::size_t Length> void literal(const char (&text)[Length])
    {
        buffer.append(text, Length - 1);
    }

    // Append an object key and colon. Precondition: name requires no JSON escaping.
    void key(std::string_view name)
    {
        raw('"');
        raw(name);
        literal("\":");
    }

    // Append text as a JSON-quoted and escaped string.
    void quoted(std::string_view text) { append_quoted_json(buffer, text); }

    // Append value as a canonical base-10 integer.
    template <class Integer> void integer(Integer value) { append_integer_text(buffer, value); }

    // Append JSON true or false.
    void boolean(bool value)
    {
        if (value) {
            buffer.append("true", 4);
        } else {
            buffer.append("false", 5);
        }
    }

    // Append a JSON array of escaped strings in vector order.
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

private:
    std::string& buffer; // Caller-owned buffer receiving appended JSON bytes.
};

} // namespace rots::persistence_codec::detail

#endif
