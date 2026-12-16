#include "character_names.h"
#include "rots/color_palette/color_palette.h"
#include "rots/persistence_codec/identity.h"
#include "schema.h"
#include <algorithm>
#include <set>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    bool channel(Fields fields, ColorValue& color, bool account)
    {
        if (!fields.field("mode", color.mode)) {
            return false;
        }
        // The server parses recognized integers even for modes that ignore
        // them. Reject bad types before taking any default or fallback path.
        if (!fields.writing) {
            std::int32_t ignored = 0;
            if (color.mode != "truecolor" && (!fields.field("r", ignored, true) || !fields.field("g", ignored, true) || !fields.field("b", ignored, true))) {
                return false;
            }
            if (color.mode != "ansi16" && color.mode != "truecolor" && !fields.field("value", ignored, true)) {
                return false;
            }
        }
        if (color.mode == "default") {
            color.value = 0;
            return true;
        }
        const auto fallback = [&]() {
            if (!fields.field("value", color.value)) {
                return false;
            }
            // An implicit RGB fallback becomes required for ANSI and can
            // change when a component changes. Preserve the chosen value.
            fields.node.fields.at("value").materialize = fields.writing;
            return true;
        };
        if (color.mode == "ansi16") {
            if (!fallback()) {
                return false;
            }
            if (color.value < 0 || color.value > 14) {
                if (!account || fields.writing) {
                    return false;
                }
                color.value = 0;
            }
            return true;
        }
        if (color.mode != "truecolor") {
            color = { };
            return account && !fields.writing;
        }
        if (!fields.field("r", color.red) || !fields.field("g", color.green) || !fields.field("b", color.blue)
            || color.red < 0 || color.red > 255 || color.green < 0 || color.green > 255 || color.blue < 0 || color.blue > 255) {
            return false;
        }
        if (!fields.writing && !fields.node.fields.count("value")) {
            color.value = color_palette::nearest_ansi_color(color.red, color.green, color.blue);
        }
        if (!fields.writing && !fields.field("value", color.value, true)) {
            return false;
        }
        if (color.value < 0 || color.value > 14) {
            color.value = color_palette::nearest_ansi_color(color.red, color.green, color.blue);
        }
        return !fields.writing || fallback();
    }

    bool setting(Fields fields, ColorSetting& slot, bool account)
    {
        if (!fields.writing && fields.node.kind == 'n') {
            auto& color = slot.foreground;
            color.mode = "ansi16";
            if (!fields.scalar(color.value)) {
                return false;
            }
            if (account) {
                // Legacy numeric slots go directly into the server's byte array.
                // Structured ANSI channels instead use the fallback in channel().
                color.value = static_cast<std::uint8_t>(color.value);
            }
            return color.value >= 0 && (account || color.value <= 14);
        }
        if (fields.writing && account && slot.foreground.mode == "ansi16" && slot.foreground.value > 14) {
            return slot.foreground.value <= 255 && slot.background.mode == "default" && fields.scalar(slot.foreground.value);
        }
        return fields.member("foreground", [&](Fields value) { return channel(value, slot.foreground, account); }, true) && fields.member("background", [&](Fields value) { return channel(value, slot.background, account); }, true);
    }

    // Only the subset shared by all characters on the account can be inherited.
    constexpr std::uint32_t SHARED_MASK = (1u << 0) | (1u << 1) | (1u << 7) | (1u << 12) | (1u << 14) | (1u << 23) | (1u << 24) | (1u << 10) | (1u << 21) | (1u << 25) | (1u << 26) | (1u << 27) | (1u << 28) | (1u << 29) | (1u << 30) | (1u << 31);

    bool preferences(Fields fields, AccountRecord& record)
    {
        if (!fields.writing) {
            record.preferences_present = fields.node.fields.count("preferences") != 0;
        }
        if (!record.preferences_present) {
            return record.preference_flags == 0 && record.colors.empty();
        }
        return fields.member("preferences", [&](Fields group) {
            auto flags = names(record.preference_flags, PREFERENCE_FLAGS);
            if (!group.sequence("flags", flags, true)) {
                return false;
            }
            const auto saved_flags = group.node.fields.find("flags");
            if (!fields.writing && saved_flags != group.node.fields.end()) {
                saved_flags->second.partial_set = true;
            }
            std::uint32_t bits = 0;
            for (const auto& name : flags) {
                for (const auto& entry : PREFERENCE_FLAGS) {
                    if (entry.name == name) {
                        bits |= entry.mask;
                    }
                }
            }
            bits &= SHARED_MASK;
            if (fields.writing && bits != record.preference_flags) {
                return false;
            }
            record.preference_flags = bits;
            return colors(group, record.colors, true);
        });
    }

    bool link_fields(Fields fields, AccountRecord::Link& link)
    {
        const bool legacy = !fields.writing && fields.node.fields.count("player_path");
        if (legacy && fields.node.fields.count("character_path")) {
            return false;
        }
        if (legacy) {
            // Keep the original token offsets while indexing this alias under its current name.
            auto field = fields.node.fields.extract("player_path");
            field.key() = "character_path";
            fields.node.fields.insert(std::move(field));
        }
        const auto path = [&](const char* key, std::string& value, const char* suffix) {
            if (!fields.field(key, value, true)) {
                return false;
            }
            if (fields.writing && value != link.character_name + suffix) {
                // Renaming a link changes the meaning of an omitted path.
                fields.node.fields.at(key).materialize = true;
            }
            return true;
        };
        return fields.field("character_name", link.character_name)
            && path("character_path", link.character_path, ".character.json")
            && path("object_path", link.object_path, ".objects.json")
            && path("exploits_path", link.exploits_path, ".exploits.json");
    }

    bool roster_name(Fields entry, std::string& name)
    {
        if (!entry.scalar(name)) {
            return false;
        }
        // Match the normalized roster key while keeping the original token spelling.
        entry.node.text = normalize(name);
        return true;
    }

    bool roster(AccountRecord& record)
    {
        std::set<std::string> linked;
        for (auto& link : record.character_links) {
            link.character_name = normalize(link.character_name);
            if (!valid_name(link.character_name) || !linked.insert(link.character_name).second) {
                return false;
            }
        }
        std::set<std::string> seen;
        for (auto& name : record.characters) {
            name = normalize(name);
            if (!valid_name(name) || !seen.insert(name).second) {
                return false;
            }
            if (!linked.count(name)) {
                record.character_links.emplace_back().character_name = name;
            }
        }
        for (auto& link : record.character_links) {
            if (link.character_path.empty()) {
                link.character_path = link.character_name + ".character.json";
            }
            if (link.object_path.empty()) {
                link.object_path = link.character_name + ".objects.json";
            }
            if (link.exploits_path.empty()) {
                link.exploits_path = link.character_name + ".exploits.json";
            }
        }
        return true;
    }
} // namespace

bool colors(Fields fields, ColorSettings& settings, bool account)
{
    const auto known = [](const std::string& key) {
        return std::find(std::begin(COLOR_KEYS), std::end(COLOR_KEYS), key) != std::end(COLOR_KEYS);
    };
    const auto visit = [&](Fields slots) {
        if (!slots.shape('{')) {
            return false;
        }
        if (!fields.writing) {
            // Index the legacy spelling under the active slot while retaining
            // the original token offsets for byte-preserving edits.
            auto legacy = slots.node.fields.extract("reserved_15");
            if (!legacy.empty()) {
                legacy.key() = "mob";
                if (!slots.node.fields.insert(std::move(legacy)).inserted) {
                    return false;
                }
            }
            for (const auto& item : slots.node.fields) {
                if (known(item.first)) {
                    settings.try_emplace(item.first);
                } else if (!account) {
                    return false;
                }
            }
        }
        for (auto& item : settings) {
            if (!known(item.first) || !slots.member(item.first, [&](Fields value) { return setting(value, item.second, account); })) {
                return false;
            }
        }
        return true;
    };
    return fields.member("colors", visit, true);
}

bool schema(Fields fields, AccountRecord& record)
{
    if (fields.writing && !roster(record)) {
        return false;
    }
    if (!(fields.field("version", record.schema_version)
            && fields.field("account_name", record.account_name)
            && fields.field("normalized_email", record.normalized_email, true) && record.schema_version == 1)) {
        return false;
    }
    record.account_name = normalize(record.account_name);
    record.normalized_email = normalize(record.normalized_email);
    return valid_name(record.account_name) && record.account_name.size() >= 3
        && (record.normalized_email.empty() || valid_email(record.normalized_email))
        && fields.array("characters", record.characters, roster_name, true)
        && fields.array("character_links", record.character_links, link_fields, true)
        && (fields.writing || roster(record))
        && fields.field("password_hash", record.password_hash, true)
        && fields.field("password_salt", record.password_salt, true)
        && fields.field("email_verified", record.email_verified, true)
        && fields.field("email_verified_by", record.email_verified_by, true)
        && fields.field("email_verified_at", record.email_verified_at, true)
        && fields.field("verification_code_hash", record.verification_code_hash, true)
        && fields.field("verification_code_sent_at", record.verification_code_sent_at, true)
        && fields.field("verification_code_expires_at", record.verification_code_expires_at, true)
        && fields.field("verification_attempt_count", record.verification_attempt_count, true)
        && fields.field("verification_last_attempt_at", record.verification_last_attempt_at, true)
        && fields.field("blocked", record.blocked, true)
        && fields.field("block_reason", record.block_reason, true)
        && fields.field("blocked_by", record.blocked_by, true)
        && fields.field("blocked_at", record.blocked_at, true)
        && fields.field("created_at", record.created_at, true)
        && fields.field("updated_at", record.updated_at, true)
        && fields.field("password_reset_at", record.password_reset_at, true)
        && fields.field("password_reset_by", record.password_reset_by, true)
        && fields.field("failed_login_count", record.failed_login_count, true)
        && fields.field("failed_login_last_at", record.failed_login_last_at, true)
        && fields.field("failed_login_last_host", record.failed_login_last_host, true)
        && fields.field("password_reset_code_hash", record.password_reset_code_hash, true)
        && fields.field("password_reset_code_sent_at", record.password_reset_code_sent_at, true)
        && fields.field("password_reset_code_expires_at", record.password_reset_code_expires_at, true)
        && fields.field("roster_sort", record.roster_sort, true)
        && fields.field("password_reset_attempt_count", record.password_reset_attempt_count, true)
        && ((!fields.writing || !record.last_played_character.empty()) ? fields.field("last_played_character", record.last_played_character, true) : true)
        && preferences(fields, record);
}
} // namespace rots::persistence_codec::detail
