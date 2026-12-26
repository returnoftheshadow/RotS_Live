#include "rots/legacy_player_codec/legacy_player_id.h"

#include "rots/text_formatting/ascii.h"

#include <charconv>
#include <cstddef>
#include <system_error>

namespace rots::legacy_player_codec {
namespace {
    // Every line starts with its key, padded to this width.
    constexpr std::size_t KEY_WIDTH = 12;

    // Removes and returns the first line of in_out_text, without its line ending.
    std::string_view take_line(std::string_view& in_out_text)
    {
        const std::size_t line_end = in_out_text.find('\n');
        std::string_view line = in_out_text.substr(0, line_end);
        if (line_end == in_out_text.npos) {
            in_out_text = { };
        } else {
            in_out_text.remove_prefix(line_end + 1);
        }

        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        return line;
    }

    // Reads the number at the start of an idnum line's value. Ignores what follows it.
    LegacyPlayerId read_id(std::string_view value)
    {
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
            value.remove_prefix(1);
        }

        if (value.size() > 1 && value.front() == '+' && ascii::is_digit(value[1])) {
            value.remove_prefix(1);
        }

        std::int64_t id = 0;
        const char* const value_end = value.data() + value.size();
        const std::from_chars_result parsed = std::from_chars(value.data(), value_end, id);
        if (parsed.ec != std::errc()) {
            return { LegacyIdStatus::DAMAGED, 0 };
        }

        return { LegacyIdStatus::FOUND, id };
    }
} // namespace

LegacyPlayerId find_legacy_player_id(std::string_view player_text)
{
    // A description runs to the next '~' and may hold lines that look like "end" or "idnum".
    bool in_description = false;
    while (!player_text.empty()) {
        const std::string_view line = take_line(player_text);
        if (in_description) {
            in_description = line.find('~') == line.npos;
            continue;
        }

        if (line == "end") {
            return { };
        }

        if (line == "description") {
            in_description = true;
            continue;
        }

        if (line.size() < KEY_WIDTH) {
            continue;
        }

        const std::string_view key_field = line.substr(0, KEY_WIDTH);
        const std::size_t key_end = key_field.find_first_of(" \t");
        const std::string_view key = key_field.substr(0, key_end);
        const std::string_view value = line.substr(KEY_WIDTH);
        if (key == "description") {
            in_description = value.find('~') == value.npos;
        } else if (key == "idnum") {
            return read_id(value);
        }
    }
    return { };
}

} // namespace rots::legacy_player_codec
