#include "rots/storage_keys/player_file_name.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <system_error>

namespace rots::storage_keys {
namespace {
    constexpr std::size_t FIELD_COUNT = 5; // Fields after the name.
    constexpr std::size_t ID_FIELD = 2; // Position of the ID among them.
    constexpr std::size_t SAVED_AT_FIELD = 3; // Position of the save time among them.

    // Reads the ID field into out_name.
    void read_id(std::string_view field, LegacyPlayerFileName& out_name)
    {
        const char* const end = field.data() + field.size();
        std::uint64_t id = 0;
        const std::from_chars_result parsed = std::from_chars(field.data(), end, id);
        out_name.id_overflowed = parsed.ec == std::errc::result_out_of_range;
        if (parsed.ec == std::errc() && parsed.ptr == end) {
            out_name.indexed_id = id;
        }
    }

    // Reads the save time field into out_name.
    void read_saved_at(std::string_view field, LegacyPlayerFileName& out_name)
    {
        const char* const begin = field.data();
        const std::size_t length = field.size();
        const char* const end = begin + length;
        std::int64_t saved_at = 0;
        const std::from_chars_result parsed = std::from_chars(begin, end, saved_at);
        if (parsed.ec == std::errc() && parsed.ptr == end) {
            out_name.saved_at = saved_at;
        }
    }
} // namespace

std::optional<LegacyPlayerFileName> parse_player_file_name(std::string_view file_name)
{
    LegacyPlayerFileName result;
    const std::size_t first_dot = file_name.find('.');
    const std::string_view name_part = file_name.substr(0, first_dot);
    result.name = std::string(name_part);
    if (result.name.empty()) {
        return std::nullopt;
    }

    if (result.name.size() == file_name.size()) {
        return result;
    }

    bool has_gap = false;
    bool has_other_text = false;
    std::string_view rest = file_name.substr(result.name.size() + 1);
    for (std::size_t index = 0; index < FIELD_COUNT; ++index) {
        const std::size_t dot = rest.find('.');
        const bool is_last = index + 1 == FIELD_COUNT;
        if (is_last != (dot == rest.npos)) {
            return std::nullopt;
        }

        const std::string_view field = rest.substr(0, dot);
        has_gap = has_gap || field.empty();
        const bool all_digits = std::all_of(field.begin(), field.end(), ascii::is_digit);
        has_other_text = has_other_text || !all_digits;
        if (index == ID_FIELD) {
            read_id(field, result);
        } else if (index == SAVED_AT_FIELD && all_digits) {
            read_saved_at(field, result);
        }

        if (!is_last) {
            rest.remove_prefix(dot + 1);
        }
    }

    result.fields = PlayerFileFields::NUMBERS;
    if (has_other_text) {
        result.fields = PlayerFileFields::OTHER;
    } else if (has_gap) {
        result.fields = PlayerFileFields::NUMBERS_WITH_GAPS;
    }

    return result;
}

bool is_saved_version(std::string_view file_name, std::string_view name)
{
    const std::optional<LegacyPlayerFileName> parsed = parse_player_file_name(file_name);
    if (!parsed || parsed->name != name) {
        return false;
    }

    if (parsed->fields == PlayerFileFields::NUMBERS) {
        return true;
    }

    return parsed->fields == PlayerFileFields::NUMBERS_WITH_GAPS && file_name.back() != '.';
}

} // namespace rots::storage_keys
