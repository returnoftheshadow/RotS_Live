#include "direct_json.h"
#include "rots/json/json_text.h"
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace rots::persistence_codec::detail {
namespace {
    // Parses a signed-32-bit integer token ending at ',' or '}' and advances in_out_pos past it.
    [[nodiscard]] bool consume_int32_token(
        const char* data, std::size_t size, std::size_t& in_out_pos) noexcept
    {
        if (in_out_pos >= size) {
            return false;
        }

        const std::size_t token_start = in_out_pos;
        if (data[in_out_pos] == '-') {
            ++in_out_pos;
        }

        const std::size_t digit_start = in_out_pos;
        if (in_out_pos >= size || !json::is_ascii_digit(data[in_out_pos])) {
            return false;
        }

        while (in_out_pos < size && json::is_ascii_digit(data[in_out_pos])) {
            ++in_out_pos;
        }

        const std::size_t digit_count = in_out_pos - digit_start;
        if (digit_count > 1 && data[digit_start] == '0') {
            return false;
        }

        // Reject "-0" so unchanged documents carrying "-0" fall back to DOM edit() and keep
        // their exact source bytes.
        if (data[token_start] == '-' && digit_count == 1 && data[digit_start] == '0') {
            return false;
        }

        if (in_out_pos >= size || (data[in_out_pos] != ',' && data[in_out_pos] != '}')) {
            return false;
        }

        std::int32_t parsed = 0;
        const auto converted = std::from_chars(data + token_start, data + in_out_pos, parsed);
        return converted.ec == std::errc() && converted.ptr == data + in_out_pos;
    }

    // True when key is listed in CANONICAL_INT_EDIT_KEYS.
    [[nodiscard]] bool is_mutable_int32_key(std::string_view key) noexcept
    {
        for (const std::string_view candidate : CANONICAL_INT_EDIT_KEYS) {
            if (candidate == key) {
                return true;
            }
        }

        return false;
    }
} // namespace

// Scans source and canonical in lockstep; at the first mismatch outside a string literal, rewinds
// to the enclosing member's key and allows the mismatch only when both sides hold canonical
// int32 tokens (excluding "-0") under a key in CANONICAL_INT_EDIT_KEYS.
bool same_canonical_with_int_edits(std::string_view source, std::string_view canonical) noexcept
{
    const char* const source_data = source.data();
    const char* const canonical_data = canonical.data();
    const std::size_t source_size = source.size();
    const std::size_t canonical_size = canonical.size();
    std::size_t source_index = 0;
    std::size_t canonical_index = 0;
    bool in_string = false;
    while (source_index < source_size && canonical_index < canonical_size) {
        if (source_data[source_index] == canonical_data[canonical_index]) {
            if (canonical_data[canonical_index] == '"') {
                in_string = !in_string;
            } else if (in_string && canonical_data[canonical_index] == '\\'
                && source_index + 1 < source_size && canonical_index + 1 < canonical_size
                && source_data[source_index + 1] == canonical_data[canonical_index + 1]) {
                source_index += 2;
                canonical_index += 2;
                continue;
            }

            ++source_index;
            ++canonical_index;
            continue;
        }

        if (in_string) {
            return false;
        }

        // Rewind over already-matched leading digits or '-' to verify we follow `":`.
        std::size_t value_start = canonical_index;
        while (value_start > 0
            && (json::is_ascii_digit(canonical_data[value_start - 1])
                || canonical_data[value_start - 1] == '-')) {
            --value_start;
        }

        const std::size_t matched_prefix = canonical_index - value_start;
        if (matched_prefix > source_index || value_start < 3
            || canonical_data[value_start - 1] != ':' || canonical_data[value_start - 2] != '"') {
            return false;
        }

        const std::size_t key_end = value_start - 2;
        std::size_t key_start = key_end;
        while (key_start > 0 && canonical_data[key_start - 1] != '"') {
            --key_start;
        }

        if (key_start == 0) {
            return false;
        }

        const std::string_view key(canonical_data + key_start, key_end - key_start);
        if (!is_mutable_int32_key(key)) {
            return false;
        }

        std::size_t next_source_pos = source_index - matched_prefix;
        std::size_t next_canonical_pos = value_start;
        if (!consume_int32_token(source_data, source_size, next_source_pos)
            || !consume_int32_token(canonical_data, canonical_size, next_canonical_pos)) {
            return false;
        }

        // Both tokens end at ',' or '}'. Different terminators are a structural difference, and
        // without this check the loop would land on the same mismatch again.
        if (source_data[next_source_pos] != canonical_data[next_canonical_pos]) {
            return false;
        }

        source_index = next_source_pos;
        canonical_index = next_canonical_pos;
    }

    return source_index == source_size && canonical_index == canonical_size;
}

} // namespace rots::persistence_codec::detail
