#include "character_names.h"
#include "rots/color_palette/color_palette.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rots::persistence_codec {
using namespace persistence_dto;
namespace {
    // The first line of a text save.
    constexpr std::string_view PLAYER_HEADER = "#player";
    // Column at which a line's value starts, after its padded field name.
    constexpr std::size_t VALUE_COLUMN = 12;
    // Longest line the text loader accepts, in bytes.
    constexpr std::size_t MAX_LINE_LENGTH = 99;
    // The text loader truncates name and title to these many bytes.
    constexpr std::size_t MAX_NAME_LENGTH = 12;
    constexpr std::size_t MAX_TITLE_LENGTH = 79;
    // A description must be shorter than this to fit the server's buffer with its terminator.
    constexpr std::size_t DESCRIPTION_BUFFER_SIZE = 512;

    // Returns the affected flags that have a saved name.
    [[nodiscard]] constexpr std::uint32_t supported_affects()
    {
        std::uint32_t mask = 0;
        for (const detail::Flag& entry : detail::AFFECTED_FLAGS) {
            mask |= entry.mask;
        }

        return mask;
    }

    // True when line is the name of a field the text loader knows. After a split host, such a bare
    // line would reset that field, so it is not treated as host text.
    [[nodiscard]] bool legacy_field(std::string_view line)
    {
        constexpr std::string_view KEYS[] = {
            "alignment",
            "act",
            "affect",
            "bodytype",
            "birth",
            "bad_pws",
            "bodyparts",
            "casting",
            "conditions0",
            "conditions1",
            "conditions2",
            "color_mask",
            "colorfg",
            "colorbg",
            "color",
            "description",
            "damage",
            "dodge",
            "ENE_regen",
            "exp",
            "encumb",
            "end",
            "freeze_lvl",
            "gold",
            "height",
            "hometown",
            "host",
            "idnum",
            "level",
            "language",
            "last_logon",
            "load_room",
            "mini_lvl",
            "morale",
            "max_mini_lv",
            "name",
            "owner",
            "ob",
            "prof",
            "played",
            "password",
            "pref",
            "perception",
            "parry",
            "permstats",
            "permabil",
            "prof_coef",
            "prof_level",
            "prof_exp",
            "race",
            "rerolls",
            "rp_flag",
            "retiredon",
            "sex",
            "shooting",
            "sp_to_learn",
            "spec",
            "skills",
            "tactics",
            "title",
            "talks",
            "twohanded",
            "tmpstats",
            "tmpabil",
            "weight",
            "wimpy",
        };
        return std::find(std::begin(KEYS), std::end(KEYS), line) != std::end(KEYS);
    }

    // The integers of one field's value, in line order.
    using Numbers = std::vector<std::int32_t>;

    // Appends value's blank-separated integers to out_numbers. Returns false when there are none
    // or one does not fit 32 bits.
    [[nodiscard]] bool numbers(std::string_view value, Numbers& out_numbers)
    {
        while (!value.empty()) {
            const std::size_t first = value.find_first_not_of(" \t");
            if (first == value.npos) {
                break;
            }

            value.remove_prefix(first);
            const std::size_t next = value.find_first_of(" \t");
            const std::string_view token = value.substr(0, next);
            const char* finish = token.data() + token.size();
            std::int32_t& number = out_numbers.emplace_back();
            const std::from_chars_result parsed = std::from_chars(token.data(), finish, number);
            if (parsed.ec != std::errc() || parsed.ptr != finish) {
                return false;
            }

            value.remove_prefix(token.size());
        }

        return !out_numbers.empty();
    }

    // Builds a character from the fields of one text save, refusing repeated and unsupported ones.
    struct PlayerText {
        // True after a host line, whose value may continue on bare lines.
        bool host_continuation = false;
        CharacterRecord record; // Only the data carried by the JSON character.
        // Fields read so far, with their slot or -1. The names borrow from the save's text.
        std::set<std::pair<std::string_view, int>> seen;
        std::map<int, CharacterRecord::Affect> effects; // Legacy slots may arrive out of order.
        std::uint32_t combined = 0; // Aggregate affected flags.
        std::array<int, 16> palette { }; // Legacy foreground overrides.

        // Stores a one-number field. Returns false on an unknown key, a non-positive idnum or a
        // version other than 1.
        [[nodiscard]] bool scalar(std::string_view key, std::int32_t value)
        {
            if (key == "version") {
                return value == 1;
            }

            if (key == "idnum") {
                if (value <= 0) {
                    return false;
                }

                const auto number = static_cast<std::uint32_t>(value);
                record.persistent_id = domain_ids::PersistentId { number };
            } else if (key == "load_room") {
                record.load_room = domain_ids::RoomVnum { value };
            } else if (key == "twohanded") {
                record.two_handed = value != 0;
            } else if (key == "act") {
                record.player_flags = detail::names(value, detail::PLAYER_FLAGS);
            } else if (key == "pref") {
                record.preference_flags = detail::names(value, detail::PREFERENCE_FLAGS);
            } else if (key == "sex") {
                record.sex = value;
            } else if (key == "race") {
                record.race = value;
            } else if (key == "bodytype") {
                record.bodytype = value;
            } else if (key == "level") {
                record.level = value;
            } else if (key == "language") {
                record.language = value;
            } else if (key == "birth") {
                record.birth = value;
            } else if (key == "played") {
                record.played_seconds = value;
            } else if (key == "weight") {
                record.weight = value;
            } else if (key == "height") {
                record.height = value;
            } else if (key == "hometown") {
                record.hometown = value;
            } else if (key == "last_logon") {
                record.last_logon = value;
            } else if (key == "sp_to_learn") {
                record.spells_to_learn = value;
            } else if (key == "alignment") {
                record.alignment = value;
            } else if (key == "wimpy") {
                record.wimp_level = value;
            } else if (key == "freeze_lvl") {
                record.freeze_level = value;
            } else if (key == "conditions0") {
                record.drunk = value;
            } else if (key == "conditions1") {
                record.full = value;
            } else if (key == "conditions2") {
                record.thirst = value;
            } else if (key == "mini_lvl") {
                record.mini_level = value;
            } else if (key == "morale") {
                record.morale = value;
            } else if (key == "owner") {
                record.owner = legacy_reference(value);
            } else if (key == "rerolls") {
                record.rerolls = value;
            } else if (key == "max_mini_lv") {
                record.max_mini_level = value;
            } else if (key == "perception") {
                record.perception = value;
            } else if (key == "rp_flag") {
                record.rp_flag = value;
            } else if (key == "retiredon") {
                record.retired_on = value;
            } else if (key == "tactics") {
                record.tactics = value;
            } else if (key == "shooting") {
                record.shooting = value;
            } else if (key == "casting") {
                record.casting = value;
            } else if (key == "ob") {
                record.points.offense = value;
            } else if (key == "damage") {
                record.points.damage = value;
            } else if (key == "ENE_regen") {
                record.points.energy_regen = value;
            } else if (key == "parry") {
                record.points.parry = value;
            } else if (key == "dodge") {
                record.points.dodge = value;
            } else if (key == "gold") {
                record.points.gold = value;
            } else if (key == "exp") {
                record.points.experience = value;
            } else if (key == "encumb") {
                record.points.encumbrance = value;
            } else if (key == "spec") {
                record.specialization = value;
            } else if (key == "color_mask") {
                record.color_mask = value;
            } else {
                // Retired bank_gold, login counters and the former class slot have no current
                // player field.
                return key == "bad_pws" || key == "prof" || key == "bank_gold";
            }

            return true;
        }

        // Stores a field whose first number selects a slot. Returns false on a repeated or unknown
        // slot.
        [[nodiscard]] bool indexed(std::string_view key, const Numbers& values)
        {
            const int index = values.front();
            if (index < 0) {
                return false;
            }

            const bool unique = seen.emplace(key, index).second;
            if (!unique) {
                return false;
            }

            if (key == "affect" && values.size() == 6 && index < 32 && values[1] > 0
                && values[1] < 256) {
                if ((static_cast<std::uint32_t>(values[5]) & ~supported_affects()) != 0u) {
                    return false;
                }

                CharacterRecord::Affect& effect = effects[index];
                effect.type = values[1];
                effect.duration = values[2];
                effect.modifier = values[3];
                effect.location = values[4];
                effect.flags = detail::names(values[5], detail::AFFECTED_FLAGS);
                combined |= static_cast<std::uint32_t>(values[5]);
                return true;
            }

            if ((key == "colorfg" || key == "colorbg") && values.size() == 6 && index < 16
                && values[1] >= 0 && values[1] <= 2) {
                // nearest_ansi_color needs 8-bit channels.
                const auto is_channel = [](int component) -> bool {
                    return component >= 0 && component <= 255;
                };
                if (values[2] < 0 || values[2] > 14) {
                    return false;
                }

                const bool valid_channels
                    = std::all_of(values.begin() + 3, values.end(), is_channel);
                if (!valid_channels) {
                    return false;
                }

                const std::string slot_key(detail::COLOR_KEYS[index]);
                ColorSetting& slot = record.colors[slot_key];
                ColorValue* color = &slot.background;
                if (key == "colorfg") {
                    color = &slot.foreground;
                    palette[index] = values[2];
                }

                if (values[1] == 2) {
                    color->mode = "truecolor";
                } else if (values[1] == 1) {
                    color->mode = "ansi16";
                } else {
                    color->mode = "default";
                }

                color->value = values[2];
                color->red = values[3];
                color->green = values[4];
                color->blue = values[5];
                return true;
            }

            if (values.size() != 2) {
                return false;
            }

            const std::int32_t value = values[1];
            if (key == "skills" && index < 256) {
                record.skills[index] = value;
            } else if (key == "talks" && index < 3) {
                record.talks[index] = value;
            } else if (key == "bodyparts" && index < 11) {
                record.points.bodypart_hit[index] = value;
            } else if (key == "color" && index < 16) {
                palette[index] = value;
            } else if ((key == "prof_coef" || key == "prof_level" || key == "prof_exp")
                && index <= 4) {
                if (index == 0) {
                    return true;
                }

                CharacterRecord::Profession& profession = record.professions[index - 1];
                if (key == "prof_level") {
                    profession.level = value;
                } else if (key == "prof_exp") {
                    profession.experience = value;
                } else {
                    profession.coeff = value;
                    profession.points = value;
                }
            } else {
                return false;
            }

            return true;
        }

        // Stores one line's value. Returns false when the line is invalid or repeats a field.
        [[nodiscard]] bool field(std::string_view key, std::string_view value)
        {
            if (key == "host" || key == "password") {
                return true;
            }

            if (key == "name") {
                record.name = value.substr(0, MAX_NAME_LENGTH);
                return seen.emplace(key, -1).second;
            }

            if (key == "title") {
                record.title = value.substr(0, MAX_TITLE_LENGTH);
                return seen.emplace(key, -1).second;
            }

            Numbers parsed;
            if (!numbers(value, parsed)) {
                return false;
            }

            if (parsed.size() == 1) {
                const bool unique = seen.emplace(key, -1).second;
                if (!unique) {
                    return false;
                }

                return scalar(key, parsed.front());
            }

            if (key == "tmpstats" || key == "permstats") {
                if (parsed.size() != 6) {
                    return false;
                }

                const bool unique = seen.emplace(key, -1).second;
                if (!unique) {
                    return false;
                }

                CharacterRecord::Abilities* stats = &record.rolled_abilities;
                if (key == "tmpstats") {
                    stats = &record.temporary_abilities;
                }

                stats->strength = parsed[0];
                stats->learning = parsed[1];
                stats->intelligence = parsed[2];
                stats->will = parsed[3];
                stats->dexterity = parsed[4];
                stats->constitution = parsed[5];
                return true;
            }

            if (key == "tmpabil" || key == "permabil") {
                if (parsed.size() != 4) {
                    return false;
                }

                const bool unique = seen.emplace(key, -1).second;
                if (!unique) {
                    return false;
                }

                CharacterRecord::Abilities* stats = &record.rolled_abilities;
                if (key == "tmpabil") {
                    stats = &record.temporary_abilities;
                    record.points.spirit = parsed[3];
                }

                stats->hit = parsed[0];
                stats->mana = parsed[1];
                stats->move = parsed[2];
                return true;
            }

            return indexed(key, parsed);
        }

        // Applies defaults and combines affects and colors after the last line. Returns false when
        // the record cannot be saved as JSON without changing it.
        [[nodiscard]] bool finish()
        {
            if (seen.count({ "version", -1 }) == 0) {
                return false;
            }

            if (record.persistent_id.value() == 0) {
                return false;
            }

            if (record.tactics < 1 || record.tactics > 5) {
                record.tactics = 3;
            }

            if (record.shooting < 1 || record.shooting > 3) {
                record.shooting = 2;
            }

            if (record.casting < 1 || record.casting > 3) {
                record.casting = 2;
            }

            for (std::pair<const int, CharacterRecord::Affect>& effect : effects) {
                record.affects.push_back(std::move(effect.second));
            }

            record.affected_flags = detail::names(combined, detail::AFFECTED_FLAGS);
            const auto color_mask = static_cast<std::uint32_t>(record.color_mask);
            for (std::size_t index = 0; index < palette.size(); ++index) {
                if (record.color_mask && index < 10) {
                    palette[index] = (color_mask >> (3 * index)) & 7;
                }

                // The historical loader promotes even a zero palette entry to ANSI reset.
                const std::string slot_key(detail::COLOR_KEYS[index]);
                ColorValue& foreground = record.colors[slot_key].foreground;
                if (foreground.mode == "default") {
                    foreground.mode = "ansi16";
                    foreground.value = palette[index];
                }

                // The JSON reader computes the separate legacy palette from RGB,
                // even when an explicit ANSI fallback survives in the channel.
                std::int32_t restored = foreground.value;
                if (foreground.mode == "truecolor") {
                    restored = color_palette::nearest_ansi_color(
                        foreground.red, foreground.green, foreground.blue);
                }

                if (restored != palette[index]) {
                    return false;
                }
            }

            const Result<std::string> encoded = encode_character(record);
            return static_cast<bool>(encoded);
        }
    };

    // True when character is CR or LF.
    [[nodiscard]] bool is_line_break(char character) noexcept
    {
        return character == '\n' || character == '\r';
    }

    // Advances past the line ends at the start of in_out_text.
    void skip_breaks(std::string_view& in_out_text)
    {
        while (!in_out_text.empty() && is_line_break(in_out_text.front())) {
            in_out_text.remove_prefix(1);
        }
    }
} // namespace

Result<CharacterRecord> LegacyMigrationAdapter::player(std::string_view text)
{
    using Response = Result<CharacterRecord>;
    if (text.find('\0') != text.npos) {
        return Response::failure(CodecError::MALFORMED);
    }

    const std::size_t header_end = text.find_first_of("\r\n");
    const std::string_view header = text.substr(0, header_end);
    if (header != PLAYER_HEADER) {
        return Response::failure(CodecError::MALFORMED);
    }

    text.remove_prefix(PLAYER_HEADER.size());
    skip_breaks(text);
    PlayerText player;
    player.record.load_room = domain_ids::RoomVnum { 0 };
    while (!text.empty()) {
        const std::size_t line_end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, line_end);
        text.remove_prefix(line.size());
        skip_breaks(text);
        if (line == "end" && text.empty()) {
            if (!player.finish()) {
                return Response::failure(CodecError::INVALID_RECORD);
            }

            return Response::success(std::move(player.record));
        }

        if (line.size() > MAX_LINE_LENGTH) {
            return Response::failure(CodecError::MALFORMED);
        }

        const std::size_t key_end = line.find_first_of(" \t\v\f");
        const std::string_view key = line.substr(0, key_end);
        // A host value can span bare lines. A known field name ends it.
        if (player.host_continuation && key.size() == line.size()) {
            if (!legacy_field(key)) {
                continue;
            }
        }

        if (line.size() < VALUE_COLUMN) {
            return Response::failure(CodecError::MALFORMED);
        }

        player.host_continuation = key == "host";
        const std::string_view value = line.substr(VALUE_COLUMN);
        if (key == "description") {
            const std::size_t end = text.find('~');
            if (end == text.npos || end >= DESCRIPTION_BUFFER_SIZE) {
                return Response::failure(CodecError::MALFORMED);
            }

            const bool unique = player.seen.emplace(key, -1).second;
            if (!unique) {
                return Response::failure(CodecError::MALFORMED);
            }

            const std::string_view description = text.substr(0, end);
            player.record.description.assign(description);
            text.remove_prefix(end + 1);
            skip_breaks(text);
        } else if (!player.field(key, value)) {
            return Response::failure(CodecError::INVALID_RECORD);
        }
    }

    return Response::failure(CodecError::MALFORMED);
}
} // namespace rots::persistence_codec
