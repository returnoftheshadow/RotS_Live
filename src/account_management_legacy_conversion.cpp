#include "account_management_legacy_conversion.h"

#include "account_management_asset_writing.h"
#include "account_management_assets.h"
#include "account_management_error_message.h"
#include "account_management_filesystem.h"
#include "account_management_identity.h"
#include "account_management_storage.h"
#include "character_json.h"
#include "exploits_json.h"
#include "objects_json.h"
#include "rots/storage_keys/player_file_name.h"
#include "utils.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/types.h>

#include <system_error>
#include <utility>
#include <vector>

namespace account {

namespace {
    std::string hex_encode(const std::string& bytes)
    {
        static constexpr char kHexDigits[] = "0123456789abcdef";

        std::string encoded;
        encoded.reserve(bytes.size() * 2);
        for (unsigned char byte : bytes) {
            encoded += kHexDigits[(byte >> 4) & 0x0F];
            encoded += kHexDigits[byte & 0x0F];
        }

        return encoded;
    }

    bool read_file_bytes(const std::string& path, bool required, LegacyAssetSnapshot* snapshot, std::string* error_message)
    {
        if (snapshot == nullptr) {
            set_error(error_message, "Snapshot output parameter must not be null.");
            return false;
        }

        FILE* file = std::fopen(path.c_str(), "rb");
        if (file == nullptr) {
            if (!required && errno == ENOENT) {
                snapshot->source_path = path;
                snapshot->encoding = "hex";
                snapshot->content.clear();
                snapshot->present = false;
                set_error(error_message, "");
                return true;
            }

            set_error(error_message, "Failed to open legacy file '" + path + "': " + std::strerror(errno));
            return false;
        }

        std::string bytes;
        char buffer[1024];
        while (true) {
            const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
            if (bytes_read > 0)
                bytes.append(buffer, bytes_read);

            if (bytes_read < sizeof(buffer)) {
                if (std::ferror(file)) {
                    std::fclose(file);
                    set_error(error_message, "Failed to read legacy file '" + path + "'.");
                    return false;
                }
                break;
            }
        }

        std::fclose(file);
        snapshot->source_path = path;
        snapshot->encoding = "hex";
        snapshot->content = hex_encode(bytes);
        snapshot->present = true;
        set_error(error_message, "");
        return true;
    }

    // Searches <root>/players/<bucket>/ for a unique versioned player file (<name>.<5 numeric
    // fields>). Sets *found and *resolved_path on match; fails if multiple files match.
    bool find_versioned_legacy_player_file_path(const std::string& root_directory, const std::string& character_name, std::string* resolved_path, bool* found, std::string* error_message)
    {
        if (resolved_path == nullptr) {
            set_error(error_message, "Resolved player-file path output must not be null.");
            return false;
        }
        if (found == nullptr) {
            set_error(error_message, "Versioned player-file presence output must not be null.");
            return false;
        }

        *found = false;

        const std::string normalized_name = normalize_account_name(character_name);
        const std::string directory_path = root_directory + "/players/" + account_bucket_for_name(normalized_name);
        DIR* directory = opendir(directory_path.c_str());
        if (directory == nullptr) {
            if (errno == ENOENT) {
                set_error(error_message, "");
                return true;
            }
            set_error(error_message, "Failed to open legacy player directory '" + directory_path + "': " + std::string(std::strerror(errno)));
            return false;
        }

        std::string matched_path;
        while (dirent* entry = readdir(directory)) {
            const char* entry_name = entry->d_name;
            if (entry_name == nullptr)
                continue;
            if (entry_name[0] == '.')
                continue;
            if (!rots::storage_keys::is_saved_version(entry_name, normalized_name))
                continue;

            const std::string candidate_path = directory_path + "/" + entry_name;
            if (!matched_path.empty()) {
                closedir(directory);
                set_error(error_message, "Multiple versioned legacy player files matched character '" + normalized_name + "'.");
                return false;
            }

            matched_path = candidate_path;
        }

        closedir(directory);
        if (matched_path.empty()) {
            set_error(error_message, "");
            return true;
        }

        *resolved_path = matched_path;
        *found = true;
        set_error(error_message, "");
        return true;
    }
} // namespace

bool find_legacy_player_file_path(const std::string& root_directory, const std::string& character_name, std::string* out_path, std::string* error_message)
{
    if (out_path == nullptr) {
        set_error(error_message, "Resolved player-file path output must not be null.");
        return false;
    }

    out_path->clear();
    bool found_versioned_path = false;
    if (!find_versioned_legacy_player_file_path(root_directory, character_name, out_path, &found_versioned_path, error_message))
        return false;

    const std::string canonical_path = legacy_player_file_path(root_directory, character_name);
    if (!found_versioned_path && path_exists(canonical_path))
        *out_path = canonical_path;
    return true;
}

bool resolve_legacy_player_file_path(const std::string& root_directory, const std::string& character_name, std::string* resolved_path, std::string* error_message)
{
    std::string found_path;
    if (!find_legacy_player_file_path(root_directory, character_name, resolved_path == nullptr ? nullptr : &found_path, error_message))
        return false;
    if (found_path.empty()) {
        set_error(error_message, "Failed to open legacy file '" + legacy_player_file_path(root_directory, character_name) + "': " + std::strerror(ENOENT));
        return false;
    }

    *resolved_path = found_path;
    return true;
}

namespace {
    // Removes the character's transitional .migration.json file if present; succeeds on ENOENT.
    bool retire_character_migration_snapshot_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message)
    {
        const std::string path = account_character_snapshot_path(root_directory, account_name, character_name);
        if (std::remove(path.c_str()) != 0 && errno != ENOENT) {
            set_error(error_message, "Failed to retire transitional migration file '" + path + "': " + std::strerror(errno));
            return false;
        }

        set_error(error_message, "");
        return true;
    }

    // `converted_source`, when given, receives what was parsed from the legacy .obj so the caller can
    // verify the written file against it. Untouched when there is no legacy file: a default file is
    // written instead, and the caller only checks that it reads back.
    bool hydrate_account_native_object_file_from_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const CharacterMigrationData& snapshot_data, std::string* error_message, objects_json::ObjectSaveData* converted_source = nullptr)
    {
        if (!snapshot_data.object_file.present)
            return write_default_account_object_file(root_directory, account_name, character_name, error_message);

        std::string object_bytes;
        if (!decode_snapshot_content(snapshot_data.object_file, &object_bytes, error_message))
            return false;

        objects_json::ObjectSaveData object_data;
        bool accepted_missing_follower_section = false;
        if (!objects_json::legacy_object_save_data_from_binary(object_bytes, &object_data, &accepted_missing_follower_section, error_message))
            return false;
        if (accepted_missing_follower_section) {
            char log_buffer[MAX_STRING_LENGTH];
            std::snprintf(log_buffer, sizeof(log_buffer),
                "Accepted legacy object file without follower section while migrating %s for account %s.",
                character_name.c_str(), account_name.c_str());
            log(log_buffer);
        }

        // Legacy saves predate recorded enchants; tag the written file so first login records them
        // while keeping converted_source at the read-back schema version for comparison.
        objects_json::ObjectSaveData unrecorded_data = object_data;
        unrecorded_data.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
        if (!write_account_object_json_file(root_directory, account_name, character_name, unrecorded_data, error_message))
            return false;

        if (converted_source != nullptr)
            *converted_source = std::move(object_data);
        return true;
    }

    // Decodes legacy player text from snapshot_data, writes account-native character JSON, and
    // populates *converted_source (when non-null) for caller-side verification.
    bool hydrate_account_native_character_file_from_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const CharacterMigrationData& snapshot_data, std::string* error_message, char_file_u* converted_source)
    {
        std::string player_text;
        if (!decode_snapshot_content(snapshot_data.player_file, &player_text, error_message))
            return false;

        ensure_player_index_entry(character_name.c_str());

        char normalized_name[MAX_INPUT_LENGTH];
        std::snprintf(normalized_name, sizeof(normalized_name), "%s", character_name.c_str());

        char_file_u stored_character {};
        if (load_char_from_text(normalized_name, player_text.c_str(), &stored_character) < 0) {
            set_error(error_message, "Legacy player data for '" + character_name + "' could not be converted into account-native character storage.");
            return false;
        }

        if (!write_account_character_file(root_directory, account_name, stored_character, error_message))
            return false;

        // Hand converted_source back for the caller to verify. Do not verify (or do anything that
        // can fail) after the write here: this step's failure path runs no rollback (see
        // stage_and_verify_legacy_migration), so a post-write failure would leave the JSON
        // behind.
        if (converted_source != nullptr)
            *converted_source = stored_character;
        return true;
    }

    // `converted_source` as for the object file above: the parsed legacy records, left untouched when
    // there is no legacy .exploits file.
    bool hydrate_account_native_exploit_file_from_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const CharacterMigrationData& snapshot_data, std::string* error_message, std::vector<exploit_record>* converted_source = nullptr)
    {
        if (!snapshot_data.exploits_file.present)
            return write_default_account_exploit_file(root_directory, account_name, character_name, error_message);

        std::string exploit_bytes;
        if (!decode_snapshot_content(snapshot_data.exploits_file, &exploit_bytes, error_message))
            return false;

        std::vector<exploit_record> records;
        if (!exploits_json::exploit_records_from_binary(exploit_bytes, &records, error_message))
            return false;

        exploits_json::ExploitHistoryData exploit_history;
        exploit_history.records = std::move(records);
        if (!write_account_exploits_json_file(root_directory, account_name, character_name, exploit_history, error_message))
            return false;

        if (converted_source != nullptr)
            *converted_source = std::move(exploit_history.records);
        return true;
    }

    // Removes generated account-native character, object, exploit, and snapshot files on rollback.
    void cleanup_account_native_migration_outputs(const std::string& root_directory, const std::string& account_name, const std::string& character_name)
    {
        std::remove(account_character_player_path(root_directory, account_name, character_name).c_str());
        std::remove(account_character_object_path(root_directory, account_name, character_name).c_str());
        std::remove(account_character_exploits_path(root_directory, account_name, character_name).c_str());
        std::remove(account_character_snapshot_path(root_directory, account_name, character_name).c_str());
    }

    // Keeps up to 2 leading chars of the local part and domain label plus the TLD
    // (e.g., "player@example.com" -> "pl***@ex***.com") for operator diagnosis without raw PII.
    std::string obfuscate_email_token(std::string_view token)
    {
        const std::size_t at_pos = token.find('@');
        if (at_pos == std::string_view::npos) {
            return std::string(token);
        }

        const bool has_multiple_ats = token.find('@', at_pos + 1) != std::string_view::npos;
        if (at_pos == 0 || at_pos + 1 >= token.size() || has_multiple_ats) {
            return "***@***";
        }

        const std::string_view local = token.substr(0, at_pos);
        const std::string_view domain = token.substr(at_pos + 1);
        std::size_t local_keep = 1;
        if (local.size() >= 3) {
            local_keep = 2;
        }

        const std::string_view local_prefix = local.substr(0, local_keep);
        std::string result(local_prefix);
        result += "***@";

        const std::size_t last_dot = domain.rfind('.');
        if (last_dot == std::string_view::npos || last_dot == 0 || last_dot + 1 >= domain.size()) {
            result += domain.substr(0, 1);
            result += "***";
            return result;
        }

        const std::string_view host = domain.substr(0, last_dot);
        const std::string_view tld = domain.substr(last_dot);
        std::size_t host_keep = 1;
        if (host.size() >= 3) {
            host_keep = 2;
        }

        result += host.substr(0, host_keep);
        result += "***";
        result += tld;
        return result;
    }

    // Returns true for characters that can appear inside an email token in filesystem paths.
    bool is_email_token_char(char character)
    {
        const unsigned char value = static_cast<unsigned char>(character);
        const bool is_alpha = (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z');
        const bool is_digit = (value >= '0' && value <= '9');
        if (is_alpha || is_digit) {
            return true;
        }

        return value == '.' || value == '_' || value == '-' || value == '+' || value == '%' || value == '@';
    }
} // namespace

std::string obfuscate_account_emails_in_error(std::string_view error_text)
{
    std::string result;
    result.reserve(error_text.size());
    std::size_t index = 0;
    while (index < error_text.size()) {
        if (!is_email_token_char(error_text[index])) {
            result.push_back(error_text[index]);
            ++index;
            continue;
        }

        const std::size_t token_start = index;
        while (index < error_text.size() && is_email_token_char(error_text[index])) {
            ++index;
        }

        const std::string_view token = error_text.substr(token_start, index - token_start);
        if (token.find('@') != std::string_view::npos) {
            result += obfuscate_email_token(token);
        } else {
            result += token;
        }
    }

    return result;
}

bool legacy_originals_are_intact(const StagedLegacyMigration& staged)
{
    const std::string player_path = staged.sources.player_file.string();
    const std::string stale_flat_path = staged.sources.stale_flat_player_file.string();
    const std::string object_path = staged.sources.object_file.string();
    const std::string exploits_path = staged.sources.exploits_file.string();
    const bool stale_flat_intact = stale_flat_path.empty()
        || path_exists(stale_flat_path) == staged.stale_flat_present;
    const bool player_exists = path_exists(player_path);
    const bool object_exists = path_exists(object_path);
    const bool exploits_exists = path_exists(exploits_path);
    return player_exists == staged.snapshot.player_file.present
        && stale_flat_intact
        && object_exists == staged.snapshot.object_file.present
        && exploits_exists == staged.snapshot.exploits_file.present;
}

namespace {
    // --- Conversion loss guard ---
    // Reads back each converted JSON file before retiring legacy originals to catch field loss.
    // Exempted char_file_u fields (not round-tripped by design; keep this list short and
    // document why each entry is exempted, since exempted fields are never verified again):
    // - player_index: recomputed from player_table on load.
    // - pwd, bad_pws, host: account layer owns auth/login notices; host is not serialized.
    // - prof: NPC-only field not maintained for player characters.
    // - profs[PROF_GENERAL]: unused slot (0); JSON serializes MAGE..WARRIOR only.
    // - PLR_CRASH and unnamed act/pref bits: transient or unmapped flags dropped by JSON.
    // - affect slot positions: reloaded packed from slot 0 (content and order are still verified).
    // - unset (0) tactics/shooting/casting and color modes: defaulted on load; non-zero must match.

    // Returns true if readback holds source's non-empty affects in order, packed from slot 0.
    bool affects_match_once_packed(const char_file_u& source, const char_file_u& readback)
    {
        int packed = 0;
        for (int index = 0; index < MAX_AFFECT; ++index) {
            const affected_type& from = source.affected[index];
            if (from.type == 0)
                continue;
            const affected_type& to = readback.affected[packed++];
            if (to.type != from.type || to.duration != from.duration || to.time_phase != from.time_phase
                || to.modifier != from.modifier || to.location != from.location
                || to.bitvector != from.bitvector || to.counter != from.counter)
                return false;
        }
        for (int index = packed; index < MAX_AFFECT; ++index) {
            const affected_type& to = readback.affected[index];
            if (to.type != 0 || to.duration != 0 || to.time_phase != 0 || to.modifier != 0
                || to.location != 0 || to.bitvector != 0 || to.counter != 0)
                return false;
        }
        return true;
    }

    // Copies exempted lossy fields from source into *comparable (see conversion loss guard above).
    void neutralize_known_lossy_transforms(const char_file_u& source, char_file_u* comparable)
    {
        // PLR_CRASH is masked off on load by apply_character_data_to_store.
        comparable->specials2.act = (comparable->specials2.act & ~PLR_CRASH) | (source.specials2.act & PLR_CRASH);

        // bad_pws is not serialized into character JSON.
        comparable->specials2.bad_pws = source.specials2.bad_pws;

        // PROF_GENERAL (slot 0) is unused and not serialized; slots 1..MAX_PROFS are still checked.
        comparable->profs.prof_coof[PROF_GENERAL] = source.profs.prof_coof[PROF_GENERAL];
        comparable->profs.prof_level[PROF_GENERAL] = source.profs.prof_level[PROF_GENERAL];
        comparable->profs.prof_exp[PROF_GENERAL] = source.profs.prof_exp[PROF_GENERAL];

        // Unnamed act/pref bits (not in kPlayerFlags/kPreferenceFlags) are dropped by JSON. A new
        // PLR_/PRF_ flag must be added to those tables, or its loss is silently accepted here.
        const long unnamed_act = ~character_json::serializable_player_flag_mask();
        const long unnamed_pref = ~character_json::serializable_preference_flag_mask();
        comparable->specials2.act = (comparable->specials2.act & ~unnamed_act) | (source.specials2.act & unnamed_act);
        comparable->specials2.pref = (comparable->specials2.pref & ~unnamed_pref) | (source.specials2.pref & unnamed_pref);

        // Normalize affect slot positions when packed content matches.
        // memcpy, not element assignment: the guard compares these bytes with memcmp, padding included.
        if (affects_match_once_packed(source, *comparable))
            std::memcpy(comparable->affected, source.affected, sizeof(source.affected));
    }

    // Zeroes fields in *comparable where source was unset (0) so load defaults do not report loss.
    void neutralize_defaulted_on_unset(const char_file_u& source, char_file_u* comparable)
    {
        if (source.specials2.tactics == 0)
            comparable->specials2.tactics = 0;
        if (source.specials2.shooting == 0)
            comparable->specials2.shooting = 0;
        if (source.specials2.casting == 0)
            comparable->specials2.casting = 0;
        for (int slot = 0; slot < MAX_COLOR_FIELDS; ++slot) {
            if (source.profs.color_settings[slot].foreground.mode == ColorValueMode::DEFAULT) {
                comparable->profs.color_settings[slot].foreground.mode = ColorValueMode::DEFAULT;
            }

            if (source.profs.color_settings[slot].background.mode == ColorValueMode::DEFAULT) {
                comparable->profs.color_settings[slot].background.mode = ColorValueMode::DEFAULT;
            }
        }
    }

    // Empty when the two describe the same character. Otherwise the name of the first field that
    // does not match, so the failure says WHICH field rather than only that something changed.
    std::string first_lossy_conversion_field(const char_file_u& source, const char_file_u& readback)
    {
        char_file_u expected = readback;
        neutralize_defaulted_on_unset(source, &expected);
        neutralize_known_lossy_transforms(source, &expected);

#define FIELD_DIFFERS(f) (std::memcmp(&source.f, &expected.f, sizeof(source.f)) != 0)
        if (source.sex != expected.sex) return "sex";
        if (source.race != expected.race) return "race";
        if (source.bodytype != expected.bodytype) return "bodytype";
        if (source.level != expected.level) return "level";
        if (source.language != expected.language) return "language";
        if (source.birth != expected.birth) return "birth";
        if (source.played != expected.played) return "played";
        if (source.weight != expected.weight) return "weight";
        if (source.height != expected.height) return "height";
        if (source.hometown != expected.hometown) return "hometown";
        if (source.last_logon != expected.last_logon) return "last_logon";
        if (std::strncmp(source.name, expected.name, sizeof(source.name)) != 0) return "name";
        if (std::strncmp(source.title, expected.title, sizeof(source.title)) != 0) return "title";
        if (std::strncmp(source.description, expected.description, sizeof(source.description)) != 0) return "description";
        if (FIELD_DIFFERS(talks)) return "talks";
        if (FIELD_DIFFERS(tmpabilities)) return "tmpabilities";
        if (FIELD_DIFFERS(constabilities)) return "constabilities";
        if (FIELD_DIFFERS(points)) return "points";
        if (FIELD_DIFFERS(skills)) return "skills";
        if (FIELD_DIFFERS(affected)) return "affected";
        if (FIELD_DIFFERS(specials2)) return "specials2";
        if (FIELD_DIFFERS(profs)) return "profs";
#undef FIELD_DIFFERS
        return std::string();
    }

    // Reads back the character file just written and proves it still describes `source`. Runs once
    // per character in its lifetime, at conversion, so the extra parse costs nothing that matters.
    bool verify_converted_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const char_file_u& source, std::string* error_message)
    {
        const std::string path = account_character_player_path(root_directory, account_name, character_name);

        std::string json_text;
        if (!read_text_file(path, &json_text, error_message)) {
            set_error(error_message, "Converted character file '" + path + "' could not be read back for verification.");
            return false;
        }

        character_json::CharacterData parsed;
        std::string parse_error;
        if (!character_json::deserialize_character_from_json(json_text, &parsed, &parse_error)) {
            // The writer produced a file the reader refuses. Reachable today: skills are keyed by
            // NAME and the skill table has duplicate names, so a character with values in two
            // same-named slots serializes to duplicate keys and will not parse back.
            set_error(error_message, "Converted character file for '" + character_name + "' cannot be read back: " + parse_error);
            return false;
        }

        char_file_u readback {};
        std::string apply_error;
        if (!character_json::apply_character_data_to_store(parsed, &readback, &apply_error)) {
            set_error(error_message, "Converted character file for '" + character_name + "' cannot be loaded back: " + apply_error);
            return false;
        }

        const std::string lossy_field = first_lossy_conversion_field(source, readback);
        if (!lossy_field.empty()) {
            set_error(error_message, "Conversion of '" + character_name + "' would lose data: field '" + lossy_field + "' does not survive the round trip.");
            return false;
        }

        return true;
    }

    // The same proof for the object file, read back the way login reads it -- JSON to structure to
    // the legacy binary the object loader consumes -- so a file login could not load is refused here
    // while the .obj still exists. No exemption list: unlike the character file, nothing in it is
    // deliberately not carried over, so any difference is real loss.
    bool verify_converted_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const objects_json::ObjectSaveData& source, std::string* error_message)
    {
        std::string object_bytes;
        std::string read_error;
        if (!read_account_object_file(root_directory, account_name, character_name, &object_bytes, &read_error)) {
            set_error(error_message, "Converted object file for '" + character_name + "' cannot be read back: " + read_error);
            return false;
        }

        objects_json::ObjectSaveData readback;
        if (!objects_json::object_save_data_from_binary(object_bytes, &readback, &read_error)) {
            set_error(error_message, "Converted object file for '" + character_name + "' cannot be loaded back: " + read_error);
            return false;
        }

        const std::string lossy_field = objects_json::first_differing_field(source, readback);
        if (!lossy_field.empty()) {
            set_error(error_message, "Conversion of '" + character_name + "' would lose data: object field '" + lossy_field + "' does not survive the round trip.");
            return false;
        }

        return true;
    }

    // Verifies that a default object file (written when no legacy .obj existed) reads back cleanly;
    // login refuses a character whose account object file exists on disk but fails to load.
    bool verify_default_object_file_reads_back(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message)
    {
        std::string object_bytes;
        std::string read_error;
        if (!read_account_object_file(root_directory, account_name, character_name, &object_bytes, &read_error)) {
            set_error(error_message, "Default object file for '" + character_name + "' cannot be read back: " + read_error);
            return false;
        }

        return true;
    }

    // The same for a default exploits file, which is an empty list, so checking that is free.
    bool verify_default_exploit_file_reads_back_empty(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message)
    {
        std::vector<exploit_record> readback;
        std::string read_error;
        if (!read_account_exploit_file(root_directory, account_name, character_name, &readback, &read_error)) {
            set_error(error_message, "Default exploit file for '" + character_name + "' cannot be read back: " + read_error);
            return false;
        }
        if (!readback.empty()) {
            set_error(error_message, "Default exploit file for '" + character_name + "' is not empty: it holds " + std::to_string(readback.size()) + " record(s).");
            return false;
        }

        return true;
    }

    // And for the exploits file, read back through the reader login uses.
    bool verify_converted_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::vector<exploit_record>& source, std::string* error_message)
    {
        std::vector<exploit_record> readback;
        std::string read_error;
        if (!read_account_exploit_file(root_directory, account_name, character_name, &readback, &read_error)) {
            set_error(error_message, "Converted exploit file for '" + character_name + "' cannot be read back: " + read_error);
            return false;
        }

        const std::string lossy_field = exploits_json::first_differing_field(source, readback);
        if (!lossy_field.empty()) {
            set_error(error_message, "Conversion of '" + character_name + "' would lose data: exploit field '" + lossy_field + "' does not survive the round trip.");
            return false;
        }

        return true;
    }
} // namespace

void roll_back_account_native_outputs_if_safe(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    const StagedLegacyMigration& staged)
{
    if (legacy_originals_are_intact(staged)) {
        cleanup_account_native_migration_outputs(root_directory, account_name, character_name);
        return;
    }

    std::fprintf(stderr,
        "SYSERR: Conversion of '%s' for account '%s' failed after its legacy files were moved; keeping the account-native files because they may be the only complete copy of the character.\n",
        character_name.c_str(),
        account_name.c_str());
}

bool stage_and_verify_legacy_migration(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    const std::string& player_file_path, const std::string& stale_flat_player_file_path,
    const std::string& object_file_path, const std::string& exploits_file_path,
    long migrated_at, StagedLegacyMigration& out_staged, std::string* out_error_message)
{
    out_staged = StagedLegacyMigration {};
    CharacterMigrationData& snapshot_data = out_staged.snapshot;
    snapshot_data.account_name = normalize_account_name(account_name);
    snapshot_data.character_name = normalize_account_name(character_name);
    snapshot_data.migrated_at = migrated_at;

    out_staged.sources.player_file = player_file_path;
    out_staged.sources.stale_flat_player_file = stale_flat_player_file_path;
    out_staged.sources.object_file = object_file_path;
    out_staged.sources.exploits_file = exploits_file_path;
    out_staged.stale_flat_present = !stale_flat_player_file_path.empty() && path_exists(stale_flat_player_file_path);

    if (!read_file_bytes(player_file_path, true, &snapshot_data.player_file, out_error_message)) {
        return false;
    }

    if (!read_file_bytes(object_file_path, false, &snapshot_data.object_file, out_error_message)) {
        return false;
    }

    if (!read_file_bytes(exploits_file_path, false, &snapshot_data.exploits_file, out_error_message)) {
        return false;
    }

    char_file_u converted_source {};
    if (!hydrate_account_native_character_file_from_migration(root_directory, account_name, character_name, snapshot_data, out_error_message, &converted_source)) {
        return false;
    }

    if (!verify_converted_character_file(root_directory, account_name, character_name, converted_source, out_error_message)) {
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    objects_json::ObjectSaveData converted_objects;
    if (!hydrate_account_native_object_file_from_migration(root_directory, account_name, character_name, snapshot_data, out_error_message, &converted_objects)) {
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    bool object_file_verified = false;
    if (snapshot_data.object_file.present) {
        object_file_verified = verify_converted_object_file(root_directory, account_name, character_name, converted_objects, out_error_message);
    } else {
        object_file_verified = verify_default_object_file_reads_back(root_directory, account_name, character_name, out_error_message);
    }

    if (!object_file_verified) {
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    std::vector<exploit_record> converted_exploits;
    if (!hydrate_account_native_exploit_file_from_migration(root_directory, account_name, character_name, snapshot_data, out_error_message, &converted_exploits)) {
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    bool exploit_file_verified = false;
    if (snapshot_data.exploits_file.present) {
        exploit_file_verified = verify_converted_exploit_file(root_directory, account_name, character_name, converted_exploits, out_error_message);
    } else {
        exploit_file_verified = verify_default_exploit_file_reads_back_empty(root_directory, account_name, character_name, out_error_message);
    }

    if (!exploit_file_verified) {
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    out_staged.idnum = converted_source.specials2.idnum;
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved
        = legacy_archive::reserve_bundle(root_directory, character_name, migrated_at, out_staged.idnum);
    if (!reserved) {
        set_error(out_error_message, reserved.error()->message);
        roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, out_staged);
        return false;
    }

    out_staged.reserved_bundle = *reserved.value();
    return true;
}

bool finalize_staged_legacy_migration(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    StagedLegacyMigration& in_out_staged, std::string* out_error_message,
    bool* out_archive_rolled_back_cleanly)
{
    if (out_archive_rolled_back_cleanly != nullptr) {
        *out_archive_rolled_back_cleanly = true;
    }

    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived
        = legacy_archive::archive_files(in_out_staged.reserved_bundle, in_out_staged.sources);
    if (!archived) {
        const legacy_archive::ArchiveFailure& failure = *archived.error();
        const bool rolled_back_cleanly = failure.unrestored_files.empty();
        if (out_archive_rolled_back_cleanly != nullptr) {
            *out_archive_rolled_back_cleanly = rolled_back_cleanly;
        }

        if (!rolled_back_cleanly) {
            in_out_staged.partial_bundle_dir = in_out_staged.reserved_bundle.bundle_dir;
            in_out_staged.partial_bundle_id = in_out_staged.reserved_bundle.bundle_id;
            const std::string bundle_dir_text = in_out_staged.partial_bundle_dir.string();
            std::fprintf(stderr,
                "SYSERR: Archive rollback for '%s' (account '%s') left %zu file(s) in '%s': %s\n",
                character_name.c_str(), account_name.c_str(),
                failure.unrestored_files.size(), bundle_dir_text.c_str(),
                failure.message.c_str());
        }

        set_error(out_error_message, failure.message);
        return false;
    }

    if (!archived.value()->warning.empty()) {
        std::fprintf(stderr,
            "SYSERR: Legacy archive for '%s' (account '%s') completed with warning: %s\n",
            character_name.c_str(), account_name.c_str(), archived.value()->warning.c_str());
    }

    // Best-effort cleanup: legacy originals are safely archived, so failing to unlink a
    // leftover transitional .migration.json must not fail the completed migration.
    std::string snapshot_retirement_error;
    if (!retire_character_migration_snapshot_file(root_directory, account_name, character_name, &snapshot_retirement_error)) {
        const std::string redacted_error = obfuscate_account_emails_in_error(snapshot_retirement_error);
        std::fprintf(stderr,
            "SYSERR: Converted '%s' for account '%s' but could not retire its transitional migration file: %s\n",
            character_name.c_str(), account_name.c_str(), redacted_error.c_str());
    }

    return true;
}

namespace {
    // Tri-state result for inspecting a legacy file during retained-link fallback quarantine.
    enum class FallbackPathPresence {
        Missing,
        Present,
        InspectFailed
    };

    // Inspects path without following symlinks; logs unexpected inspection errors.
    FallbackPathPresence inspect_fallback_path(const std::filesystem::path& path,
        const std::string& character_name, const std::string& account_name, const char* label)
    {
        if (path.empty()) {
            return FallbackPathPresence::Missing;
        }

        std::error_code status_error;
        const std::filesystem::file_status status = std::filesystem::symlink_status(path, status_error);
        if (status_error && status_error != std::errc::no_such_file_or_directory) {
            const std::string error_text = status_error.message();
            std::fprintf(stderr,
                "SYSERR: Failed to inspect %s for retained link '%s' (account '%s'): %s\n",
                label, character_name.c_str(), account_name.c_str(), error_text.c_str());
            return FallbackPathPresence::InspectFailed;
        }

        if (status_error || status.type() == std::filesystem::file_type::not_found) {
            return FallbackPathPresence::Missing;
        }

        return FallbackPathPresence::Present;
    }
} // namespace

std::string retire_remaining_legacy_files_for_retained_link(const std::string& root_directory,
    const std::string& account_name, const std::string& character_name,
    long migrated_at, const StagedLegacyMigration& staged)
{
    const FallbackPathPresence player_presence = inspect_fallback_path(
        staged.sources.player_file, character_name, account_name, "legacy player file");
    const FallbackPathPresence stale_flat_presence = inspect_fallback_path(
        staged.sources.stale_flat_player_file, character_name, account_name, "stale flat player file");
    if (player_presence == FallbackPathPresence::InspectFailed
        || stale_flat_presence == FallbackPathPresence::InspectFailed) {
        return " Failed to inspect remaining live legacy files; operator intervention is required.";
    }

    const bool player_exists = player_presence == FallbackPathPresence::Present;
    const bool stale_flat_exists = stale_flat_presence == FallbackPathPresence::Present;
    if (!player_exists && !stale_flat_exists) {
        return "";
    }

    legacy_archive::LegacyFileSet remaining;
    if (player_exists) {
        remaining.player_file = staged.sources.player_file;
        if (stale_flat_exists) {
            remaining.stale_flat_player_file = staged.sources.stale_flat_player_file;
        }
    } else {
        remaining.player_file = staged.sources.stale_flat_player_file;
    }

    const FallbackPathPresence object_presence = inspect_fallback_path(
        staged.sources.object_file, character_name, account_name, "legacy object file");
    if (object_presence == FallbackPathPresence::Present) {
        remaining.object_file = staged.sources.object_file;
    }

    const FallbackPathPresence exploits_presence = inspect_fallback_path(
        staged.sources.exploits_file, character_name, account_name, "legacy exploits file");
    if (exploits_presence == FallbackPathPresence::Present) {
        remaining.exploits_file = staged.sources.exploits_file;
    }

    if (!staged.partial_bundle_dir.empty()) {
        const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> reused
            = legacy_archive::archive_remaining_files_into_bundle(
                staged.partial_bundle_dir, staged.partial_bundle_id, remaining);
        if (reused) {
            const legacy_archive::ArchivedBundle& reused_archived = *reused.value();
            if (!reused_archived.warning.empty()) {
                std::fprintf(stderr,
                    "SYSERR: Fallback archive '%s' for retained link '%s' (account '%s') completed with warning: %s\n",
                    reused_archived.bundle_id.c_str(), character_name.c_str(), account_name.c_str(),
                    reused_archived.warning.c_str());
            }

            std::fprintf(stderr,
                "SYSERR: Moved remaining legacy files for retained link '%s' (account '%s') into existing partial archive bundle '%s' to keep the bundle complete.\n",
                character_name.c_str(), account_name.c_str(), reused_archived.bundle_id.c_str());
            return " Remaining live legacy files were moved to archive bundle '" + reused_archived.bundle_id + "'.";
        }

        std::fprintf(stderr,
            "SYSERR: Could not reuse partial archive bundle '%s' for retained link '%s' (account '%s'): %s; reserving a new fallback bundle.\n",
            staged.partial_bundle_id.c_str(), character_name.c_str(), account_name.c_str(),
            reused.error()->message.c_str());
    }

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_fallback
        = legacy_archive::reserve_bundle(root_directory, character_name, migrated_at, staged.idnum);
    if (!reserved_fallback) {
        std::fprintf(stderr,
            "SYSERR: Failed to reserve fallback archive bundle for retained link '%s' (account '%s'): %s. Operator intervention is required to avoid duplicate boot-index entries.\n",
            character_name.c_str(), account_name.c_str(), reserved_fallback.error()->message.c_str());
        return " Failed to quarantine remaining live legacy files; operator intervention is required.";
    }

    legacy_archive::ReservedBundle fallback_bundle = *reserved_fallback.value();
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> fallback_archived_outcome
        = legacy_archive::archive_files(fallback_bundle, remaining);
    if (!fallback_archived_outcome) {
        std::fprintf(stderr,
            "SYSERR: Failed to move remaining legacy files aside for retained link '%s' (account '%s'): %s. Operator intervention is required to avoid duplicate boot-index entries.\n",
            character_name.c_str(), account_name.c_str(),
            fallback_archived_outcome.error()->message.c_str());
        return " Failed to quarantine remaining live legacy files; operator intervention is required.";
    }

    const legacy_archive::ArchivedBundle& fallback_archived = *fallback_archived_outcome.value();
    if (!fallback_archived.warning.empty()) {
        std::fprintf(stderr,
            "SYSERR: Fallback archive '%s' for retained link '%s' (account '%s') completed with warning: %s\n",
            fallback_archived.bundle_id.c_str(), character_name.c_str(), account_name.c_str(),
            fallback_archived.warning.c_str());
    }

    std::fprintf(stderr,
        "SYSERR: Moved remaining legacy files for retained link '%s' (account '%s') into fallback archive bundle '%s' to prevent duplicate boot-index entries.\n",
        character_name.c_str(), account_name.c_str(), fallback_archived.bundle_id.c_str());
    return " Remaining live legacy files were moved to archive bundle '" + fallback_archived.bundle_id + "'.";
}

} // namespace account
