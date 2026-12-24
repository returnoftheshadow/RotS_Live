#include "character_names.h"
#include "rots/color_palette/color_palette.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_paths.h"
#include "schema.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
using storage_keys::normalize;
using storage_keys::valid_email;
using storage_keys::valid_name;
namespace {
    // Maps one color channel. An account read resets an unknown mode to default; a character read
    // rejects it.
    [[nodiscard]] bool channel(Fields fields, ColorValue& in_out_color, ColorOwner owner)
    {
        if (!fields.field("mode", in_out_color.mode)) {
            return false;
        }

        // The server parses recognized integers even for modes that ignore
        // them. Reject bad types before taking any default or fallback path.
        if (!fields.writing) {
            std::int32_t ignored = 0;
            if (in_out_color.mode != "truecolor"
                && (!fields.field("r", ignored, Presence::OPTIONAL)
                    || !fields.field("g", ignored, Presence::OPTIONAL)
                    || !fields.field("b", ignored, Presence::OPTIONAL))) {
                return false;
            }

            if (in_out_color.mode != "ansi16" && in_out_color.mode != "truecolor"
                && !fields.field("value", ignored, Presence::OPTIONAL)) {
                return false;
            }
        }

        if (in_out_color.mode == "default") {
            in_out_color.value = 0;
            return true;
        }

        const auto fallback = [&]() -> bool {
            if (!fields.field("value", in_out_color.value)) {
                return false;
            }

            // An implicit RGB fallback becomes required for ANSI and can
            // change when a component changes. Preserve the chosen value.
            fields.node.fields.at("value").materialize = fields.writing;
            return true;
        };
        if (in_out_color.mode == "ansi16") {
            if (!fallback()) {
                return false;
            }

            if (in_out_color.value < 0 || in_out_color.value > 14) {
                if (owner == ColorOwner::CHARACTER || fields.writing) {
                    return false;
                }

                in_out_color.value = 0;
            }

            return true;
        }

        if (in_out_color.mode != "truecolor") {
            in_out_color = { };
            return owner == ColorOwner::ACCOUNT && !fields.writing;
        }

        if (!fields.field("r", in_out_color.red) || !fields.field("g", in_out_color.green)
            || !fields.field("b", in_out_color.blue) || in_out_color.red < 0
            || in_out_color.red > 255 || in_out_color.green < 0 || in_out_color.green > 255
            || in_out_color.blue < 0 || in_out_color.blue > 255) {
            return false;
        }

        if (!fields.writing && !fields.node.fields.count("value")) {
            in_out_color.value = color_palette::nearest_ansi_color(
                in_out_color.red, in_out_color.green, in_out_color.blue);
        }

        if (!fields.writing && !fields.field("value", in_out_color.value, Presence::OPTIONAL)) {
            return false;
        }

        if (in_out_color.value < 0 || in_out_color.value > 14) {
            in_out_color.value = color_palette::nearest_ansi_color(
                in_out_color.red, in_out_color.green, in_out_color.blue);
        }

        return !fields.writing || fallback();
    }

    // Maps one color slot, accepting a bare number as a legacy ANSI foreground.
    [[nodiscard]] bool setting(Fields fields, ColorSetting& in_out_slot, ColorOwner owner)
    {
        if (!fields.writing && fields.node.kind == 'n') {
            ColorValue& color = in_out_slot.foreground;
            color.mode = "ansi16";
            if (!fields.scalar(color.value)) {
                return false;
            }

            if (owner == ColorOwner::ACCOUNT) {
                // Legacy numeric slots go directly into the server's byte array.
                // Structured ANSI channels instead use the fallback in channel().
                color.value = static_cast<std::uint8_t>(color.value);
            }

            return color.value >= 0 && (owner == ColorOwner::ACCOUNT || color.value <= 14);
        }

        if (fields.writing && owner == ColorOwner::ACCOUNT
            && in_out_slot.foreground.mode == "ansi16" && in_out_slot.foreground.value > 14) {
            return in_out_slot.foreground.value <= 255 && in_out_slot.background.mode == "default"
                && fields.scalar(in_out_slot.foreground.value);
        }

        const auto foreground = [&](Fields value) -> bool {
            return channel(value, in_out_slot.foreground, owner);
        };
        const auto background = [&](Fields value) -> bool {
            return channel(value, in_out_slot.background, owner);
        };
        return fields.member("foreground", foreground, Presence::OPTIONAL)
            && fields.member("background", background, Presence::OPTIONAL);
    }

    // The preference bits shared by all characters on the account. Only these can be inherited.
    constexpr std::uint32_t SHARED_MASK = (1u << 0) | (1u << 1) | (1u << 7) | (1u << 10)
        | (1u << 12) | (1u << 14) | (1u << 21) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26)
        | (1u << 27) | (1u << 28) | (1u << 29) | (1u << 30) | (1u << 31);

    // Maps the optional preferences object. Reading drops flags outside SHARED_MASK; writing one
    // fails.
    [[nodiscard]] bool preferences(Fields fields, AccountRecord& in_out_record)
    {
        if (!fields.writing) {
            in_out_record.preferences_present = fields.node.fields.count("preferences") != 0;
        }

        if (!in_out_record.preferences_present) {
            return in_out_record.preference_flags == 0 && in_out_record.colors.empty();
        }

        return fields.member("preferences", [&](Fields group) -> bool {
            std::vector<std::string> flags = names(in_out_record.preference_flags, PREFERENCE_FLAGS);
            if (!group.sequence("flags", flags, Presence::OPTIONAL)) {
                return false;
            }

            const auto saved_flags = group.node.fields.find("flags");
            if (!fields.writing && saved_flags != group.node.fields.end()) {
                saved_flags->value().partial_set = true;
            }

            std::uint32_t bits = 0;
            for (const std::string& name : flags) {
                for (const Flag& entry : PREFERENCE_FLAGS) {
                    if (entry.name == name) {
                        bits |= entry.mask;
                    }
                }
            }

            bits &= SHARED_MASK;
            if (fields.writing && bits != in_out_record.preference_flags) {
                return false;
            }

            in_out_record.preference_flags = bits;
            return colors(group, in_out_record.colors, ColorOwner::ACCOUNT);
        });
    }

    // Maps one character link, accepting player_path for character_path on read.
    [[nodiscard]] bool link_fields(Fields fields, AccountRecord::Link& in_out_link)
    {
        const bool legacy = !fields.writing && fields.node.fields.count("player_path");
        if (legacy && fields.node.fields.count("character_path")) {
            return false;
        }

        if (legacy) {
            // Keep the original token offsets while indexing this alias under its current name.
            if (fields.node.fields.rename_key("player_path", "character_path")
                != RenameResult::RENAMED) {
                return false;
            }
        }

        const auto path = [&](std::string_view key, std::string& in_out_value,
                              const char* suffix) -> bool {
            if (!fields.field(key, in_out_value, Presence::OPTIONAL)) {
                return false;
            }

            if (fields.writing && in_out_value != in_out_link.character_name + suffix) {
                // Renaming a link changes the meaning of an omitted path.
                fields.node.fields.find(key)->value().materialize = true;
            }

            return true;
        };
        return fields.field("character_name", in_out_link.character_name)
            && path("character_path", in_out_link.character_path, storage_keys::CHARACTER_SUFFIX)
            && path("object_path", in_out_link.object_path, storage_keys::INVENTORY_SUFFIX)
            && path("exploits_path", in_out_link.exploits_path, storage_keys::EXPLOITS_SUFFIX);
    }

    [[nodiscard]] bool roster_name(Fields entry, std::string& in_out_name)
    {
        if (!entry.scalar(in_out_name)) {
            return false;
        }

        // Match the normalized roster key while keeping the original token spelling.
        entry.node.text = normalize(in_out_name);
        return true;
    }

    // Normalizes the names, adds a link for each unlinked character and fills empty paths. Returns
    // false on an invalid or repeated name.
    [[nodiscard]] bool roster(AccountRecord& in_out_record)
    {
        std::set<std::string> linked;
        for (AccountRecord::Link& link : in_out_record.character_links) {
            link.character_name = normalize(link.character_name);
            if (!valid_name(link.character_name) || !linked.insert(link.character_name).second) {
                return false;
            }
        }

        std::set<std::string> seen;
        for (std::string& name : in_out_record.characters) {
            name = normalize(name);
            if (!valid_name(name) || !seen.insert(name).second) {
                return false;
            }

            if (!linked.count(name)) {
                in_out_record.character_links.emplace_back().character_name = name;
            }
        }

        for (AccountRecord::Link& link : in_out_record.character_links) {
            if (link.character_path.empty()) {
                link.character_path = link.character_name + storage_keys::CHARACTER_SUFFIX;
            }

            if (link.object_path.empty()) {
                link.object_path = link.character_name + storage_keys::INVENTORY_SUFFIX;
            }

            if (link.exploits_path.empty()) {
                link.exploits_path = link.character_name + storage_keys::EXPLOITS_SUFFIX;
            }
        }

        return true;
    }
} // namespace

bool colors(Fields fields, ColorSettings& in_out_settings, ColorOwner owner)
{
    const auto known = [](std::string_view key) -> bool {
        return std::find(std::begin(COLOR_KEYS), std::end(COLOR_KEYS), key) != std::end(COLOR_KEYS);
    };
    const auto visit = [&](Fields slots) -> bool {
        if (!slots.shape('{')) {
            return false;
        }

        if (!fields.writing) {
            // Index the legacy spelling under the active slot while retaining
            // the original token offsets for byte-preserving edits.
            if (slots.node.fields.rename_key("reserved_15", "mob") == RenameResult::COLLISION) {
                return false;
            }

            for (const FieldEntry& item : slots.node.fields) {
                if (known(item.key())) {
                    in_out_settings.try_emplace(item.key());
                } else if (owner == ColorOwner::CHARACTER) {
                    return false;
                }
            }
        }

        for (std::pair<const std::string, ColorSetting>& item : in_out_settings) {
            const auto map_slot = [&](Fields value) -> bool {
                return setting(value, item.second, owner);
            };
            if (!known(item.first) || !slots.member(item.first, map_slot)) {
                return false;
            }
        }

        return true;
    };
    return fields.member("colors", visit, Presence::OPTIONAL);
}

bool schema(Fields fields, AccountRecord& in_out_record)
{
    if (fields.writing && !roster(in_out_record)) {
        return false;
    }

    if (!fields.field("version", in_out_record.schema_version)
        || !fields.field("account_name", in_out_record.account_name)
        || !fields.field(
            "normalized_email", in_out_record.normalized_email, Presence::OPTIONAL)
        || in_out_record.schema_version != 1) {
        return false;
    }

    in_out_record.account_name = normalize(in_out_record.account_name);
    in_out_record.normalized_email = normalize(in_out_record.normalized_email);
    const bool omit_last_played = fields.writing && in_out_record.last_played_character.empty();
    return valid_name(in_out_record.account_name) && in_out_record.account_name.size() >= 3
        && (in_out_record.normalized_email.empty() || valid_email(in_out_record.normalized_email))
        && fields.array("characters", in_out_record.characters, roster_name, Presence::OPTIONAL)
        && fields.array(
            "character_links", in_out_record.character_links, link_fields, Presence::OPTIONAL)
        && (fields.writing || roster(in_out_record))
        && fields.field("password_hash", in_out_record.password_hash, Presence::OPTIONAL)
        && fields.field("password_salt", in_out_record.password_salt, Presence::OPTIONAL)
        && fields.field("email_verified", in_out_record.email_verified, Presence::OPTIONAL)
        && fields.field("email_verified_by", in_out_record.email_verified_by, Presence::OPTIONAL)
        && fields.field("email_verified_at", in_out_record.email_verified_at, Presence::OPTIONAL)
        && fields.field(
            "verification_code_hash", in_out_record.verification_code_hash, Presence::OPTIONAL)
        && fields.field("verification_code_sent_at",
            in_out_record.verification_code_sent_at, Presence::OPTIONAL)
        && fields.field("verification_code_expires_at",
            in_out_record.verification_code_expires_at, Presence::OPTIONAL)
        && fields.field("verification_attempt_count",
            in_out_record.verification_attempt_count, Presence::OPTIONAL)
        && fields.field("verification_last_attempt_at",
            in_out_record.verification_last_attempt_at, Presence::OPTIONAL)
        && fields.field("blocked", in_out_record.blocked, Presence::OPTIONAL)
        && fields.field("block_reason", in_out_record.block_reason, Presence::OPTIONAL)
        && fields.field("blocked_by", in_out_record.blocked_by, Presence::OPTIONAL)
        && fields.field("blocked_at", in_out_record.blocked_at, Presence::OPTIONAL)
        && fields.field("created_at", in_out_record.created_at, Presence::OPTIONAL)
        && fields.field("updated_at", in_out_record.updated_at, Presence::OPTIONAL)
        && fields.field("password_reset_at", in_out_record.password_reset_at, Presence::OPTIONAL)
        && fields.field("password_reset_by", in_out_record.password_reset_by, Presence::OPTIONAL)
        && fields.field("failed_login_count", in_out_record.failed_login_count, Presence::OPTIONAL)
        && fields.field(
            "failed_login_last_at", in_out_record.failed_login_last_at, Presence::OPTIONAL)
        && fields.field(
            "failed_login_last_host", in_out_record.failed_login_last_host, Presence::OPTIONAL)
        && fields.field(
            "password_reset_code_hash", in_out_record.password_reset_code_hash, Presence::OPTIONAL)
        && fields.field("password_reset_code_sent_at",
            in_out_record.password_reset_code_sent_at, Presence::OPTIONAL)
        && fields.field("password_reset_code_expires_at",
            in_out_record.password_reset_code_expires_at, Presence::OPTIONAL)
        && fields.field("roster_sort", in_out_record.roster_sort, Presence::OPTIONAL)
        && fields.field("password_reset_attempt_count",
            in_out_record.password_reset_attempt_count, Presence::OPTIONAL)
        && (omit_last_played
            || fields.field("last_played_character", in_out_record.last_played_character,
                Presence::OPTIONAL))
        && preferences(fields, in_out_record);
}
} // namespace rots::persistence_codec::detail
