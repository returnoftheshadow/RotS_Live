#include "character_names.h"
#include "rots/color_palette/color_palette.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <set>

namespace rots::persistence_codec {
using namespace persistence_dto;
namespace {
    constexpr std::uint32_t supported_affects()
    {
        std::uint32_t mask = 0;
        for (const auto& entry : detail::AFFECTED_FLAGS) {
            mask |= entry.mask;
        }
        return mask;
    }

    // Unlike unknown text, a bare field after a split host resets a value
    // in the old loader. Do not guess whether that line belongs to the host.
    bool legacy_field(std::string_view line)
    {
        constexpr std::string_view keys[] = {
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
        return std::find(std::begin(keys), std::end(keys), line) != std::end(keys);
    }

    using Numbers = std::vector<std::int32_t>;
    bool numbers(std::string_view value, Numbers& output)
    {
        while (!value.empty()) {
            const auto first = value.find_first_not_of(" \t");
            if (first == value.npos) {
                break;
            }
            value.remove_prefix(first);
            const auto next = value.find_first_of(" \t");
            const auto token = value.substr(0, next);
            const auto finish = token.data() + token.size();
            auto parsed = std::from_chars(token.data(), finish, output.emplace_back());
            if (parsed.ec != std::errc() || parsed.ptr != finish) {
                return false;
            }
            value.remove_prefix(token.size());
        }
        return !output.empty();
    }

    struct PlayerText {
        bool host_continuation = false; // Boundary for historical split host lines.
        CharacterRecord record; // Only the data carried by the JSON character.
        std::set<std::pair<std::string_view, int>> seen; // Reject conflicting field or slot assignments.
        std::map<int, CharacterRecord::Affect> effects; // Legacy slots may arrive out of order.
        std::uint32_t combined = 0; // Aggregate affected flags.
        std::array<int, 16> palette { }; // Legacy foreground overrides.

        bool scalar(std::string_view key, std::int32_t value)
        {
            if (key == "version") {
                return value == 1;
            }
            if (key == "idnum") {
                if (value <= 0) {
                    return false;
                }
                record.persistent_id = domain_ids::PersistentId { static_cast<std::uint32_t>(value) };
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
                // Retired bank_gold, login counters and the former class slot have no current player field.
                return key == "bad_pws" || key == "prof" || key == "bank_gold";
            }
            return true;
        }

        bool indexed(std::string_view key, const Numbers& values)
        {
            const int index = values.front();
            if (index < 0 || !seen.emplace(key, index).second) {
                return false;
            }
            if (key == "affect" && values.size() == 6 && index < 32 && values[1] > 0 && values[1] < 256) {
                if (static_cast<std::uint32_t>(values[5]) & ~supported_affects()) {
                    return false;
                }
                auto& effect = effects[index];
                effect.type = values[1];
                effect.duration = values[2];
                effect.modifier = values[3];
                effect.location = values[4];
                effect.flags = detail::names(values[5], detail::AFFECTED_FLAGS);
                combined |= static_cast<std::uint32_t>(values[5]);
                return true;
            }
            if ((key == "colorfg" || key == "colorbg") && values.size() == 6 && index < 16 && values[1] >= 0 && values[1] <= 2) {
                // Check before computing color distances or narrowing legacy bytes.
                if (values[2] < 0 || values[2] > 14 || !std::all_of(values.begin() + 3, values.end(), [](int component) {
                        return component >= 0 && component <= 255;
                    })) {
                    return false;
                }
                auto& slot = record.colors[std::string(detail::COLOR_KEYS[index])];
                auto& color = key == "colorfg" ? slot.foreground : slot.background;
                color.mode = values[1] == 2 ? "truecolor" : values[1] == 1 ? "ansi16"
                                                                           : "default";
                if (key == "colorfg") {
                    palette[index] = values[2];
                }
                color.value = values[2];
                color.red = values[3];
                color.green = values[4];
                color.blue = values[5];
                return true;
            }
            if (values.size() != 2) {
                return false;
            }
            const auto value = values[1];
            if (key == "skills" && index < 256) {
                record.skills[index] = value;
            } else if (key == "talks" && index < 3) {
                record.talks[index] = value;
            } else if (key == "bodyparts" && index < 11) {
                record.points.bodypart_hit[index] = value;
            } else if (key == "color" && index < 16) {
                palette[index] = value;
            } else if ((key == "prof_coef" || key == "prof_level" || key == "prof_exp") && index <= 4) {
                if (index == 0) {
                    return true;
                }
                auto& profession = record.professions[index - 1];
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

        bool field(std::string_view key, std::string_view value)
        {
            if (key == "host" || key == "password") {
                return true;
            }
            if (key == "name" || key == "title") {
                // Mirror copy_key_string. Migration separately requires exact ownership after truncation.
                (key == "name" ? record.name : record.title) = value.substr(0, key == "name" ? 12 : 79);
                return seen.emplace(key, -1).second;
            }
            Numbers parsed;
            if (!numbers(value, parsed)) {
                return false;
            }
            if (parsed.size() == 1) {
                return seen.emplace(key, -1).second && scalar(key, parsed.front());
            }
            if (key == "tmpstats" || key == "permstats") {
                if (parsed.size() != 6 || !seen.emplace(key, -1).second) {
                    return false;
                }
                auto& stats = key == "tmpstats" ? record.temporary_abilities : record.rolled_abilities;
                stats.strength = parsed[0];
                stats.learning = parsed[1];
                stats.intelligence = parsed[2];
                stats.will = parsed[3];
                stats.dexterity = parsed[4];
                stats.constitution = parsed[5];
                return true;
            }
            if (key == "tmpabil" || key == "permabil") {
                if (parsed.size() != 4 || !seen.emplace(key, -1).second) {
                    return false;
                }
                auto& stats = key == "tmpabil" ? record.temporary_abilities : record.rolled_abilities;
                stats.hit = parsed[0];
                stats.mana = parsed[1];
                stats.move = parsed[2];
                if (key == "tmpabil") {
                    record.points.spirit = parsed[3];
                }
                return true;
            }
            return indexed(key, parsed);
        }

        bool finish()
        {
            if (!seen.count({ "version", -1 }) || !record.persistent_id.value()) {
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
            for (auto& effect : effects) {
                record.affects.push_back(std::move(effect.second));
            }
            record.affected_flags = detail::names(combined, detail::AFFECTED_FLAGS);
            for (std::size_t index = 0; index < palette.size(); ++index) {
                if (record.color_mask && index < 10) {
                    palette[index] = (static_cast<std::uint32_t>(record.color_mask) >> (3 * index)) & 7;
                }
                // The historical loader promotes even a zero palette entry to ANSI reset.
                auto& foreground = record.colors[std::string(detail::COLOR_KEYS[index])].foreground;
                if (foreground.mode == "default") {
                    foreground.mode = "ansi16";
                    foreground.value = palette[index];
                }
                // The JSON reader computes the separate legacy palette from RGB,
                // even when an explicit ANSI fallback survives in the channel.
                const auto restored = foreground.mode == "truecolor"
                    ? color_palette::nearest_ansi_color(foreground.red, foreground.green, foreground.blue)
                    : foreground.value;
                if (restored != palette[index]) {
                    return false;
                }
            }
            return static_cast<bool>(encode_character(record));
        }
    };

    void skip_breaks(std::string_view& text)
    {
        while (!text.empty() && (text.front() == '\n' || text.front() == '\r')) {
            text.remove_prefix(1);
        }
    }
} // namespace

Result<CharacterRecord> LegacyMigrationAdapter::player(std::string_view text)
{
    using Response = Result<CharacterRecord>;
    if (text.find('\0') != text.npos || text.substr(0, text.find_first_of("\r\n")) != "#player") {
        return Response::failure(CodecError::Malformed);
    }
    text.remove_prefix(7);
    skip_breaks(text);
    PlayerText player;
    player.record.load_room = domain_ids::RoomVnum { 0 };
    while (!text.empty()) {
        const auto line = text.substr(0, text.find_first_of("\r\n"));
        text.remove_prefix(line.size());
        skip_breaks(text);
        if (line == "end" && text.empty()) {
            if (!player.finish()) {
                return Response::failure(CodecError::InvalidRecord);
            }
            return Response::success(std::move(player.record));
        }
        if (line.size() > 99) {
            return Response::failure(CodecError::Malformed);
        }
        const auto key = line.substr(0, line.find_first_of(" \t\v\f"));
        // Old host values can span several unpadded lines. Their length is
        // independent of the field width. Never consume a record terminator.
        if (player.host_continuation && key.size() == line.size() && !legacy_field(key)) {
            continue;
        }
        if (line.size() < 12) {
            return Response::failure(CodecError::Malformed);
        }
        player.host_continuation = key == "host";
        if (key == "description") {
            const auto end = text.find('~');
            if (end == text.npos || end >= 512 || !player.seen.emplace(key, -1).second) {
                return Response::failure(CodecError::Malformed);
            }
            player.record.description.assign(text.substr(0, end));
            text.remove_prefix(end + 1);
            skip_breaks(text);
        } else if (!player.field(key, line.substr(12))) {
            return Response::failure(CodecError::InvalidRecord);
        }
    }
    return Response::failure(CodecError::Malformed);
}
} // namespace rots::persistence_codec
