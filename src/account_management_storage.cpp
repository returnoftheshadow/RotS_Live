#include "account_management_storage.h"

#include "account_cache.h"
#include "account_index.h"
#include "account_management_error_message.h"
#include "account_management_filesystem.h"
#include "account_management_identity.h"
#include "account_management_record_lookup.h"
#include "account_management_stored_paths.h"
#include "character_json.h"
#include "rots/json/json_utils.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "utils.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <sstream>
#include <utility>

namespace account {

namespace {
    using CharacterLinkReference = AccountData::CharacterLinkReference;

    std::string json_path_or_empty(const std::string& path)
    {
        return path.empty() ? "" : path;
    }

    FILE* open_secure_output_file(const std::string& path, std::string* error_message)
    {
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) {
            set_error(error_message, "Failed to open output file '" + path + "': " + std::strerror(errno));
            return nullptr;
        }

        FILE* file = fdopen(fd, "w");
        if (file == nullptr) {
            close(fd);
            set_error(error_message, "Failed to create stream for output file '" + path + "': " + std::strerror(errno));
            return nullptr;
        }

        return file;
    }

    std::string legacy_account_file_path_from_account_name(const std::string& root_directory, const std::string& account_name)
    {
        const std::string normalized_name = normalize_account_name(account_name);
        return root_directory + "/accounts/" + account_bucket_for_name(normalized_name) + "/" + normalized_name + ".json";
    }

    rots::json::JsonStatus parse_character_link(rots::json::JsonReader& reader, CharacterLinkReference* link)
    {
        if (link == nullptr) {
            return rots::json::JsonStatus::failure(rots::json::JsonError {
                rots::json::JsonErrorCode::INVALID_ARGUMENT,
                "Character link output parameter must not be null." });
        }

        return reader.parse_object([link](std::string_view key, rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
            if (key == "character_name") {
                const rots::json::JsonResult<std::string> parsed = nested_reader.parse_string();
                return rots::json::assign_parsed(parsed, link->character_name);
            }

            if (key == "character_path" || key == "player_path") {
                const rots::json::JsonResult<std::string> parsed = nested_reader.parse_string();
                return rots::json::assign_parsed(parsed, link->character_path);
            }

            if (key == "object_path") {
                const rots::json::JsonResult<std::string> parsed = nested_reader.parse_string();
                return rots::json::assign_parsed(parsed, link->object_path);
            }

            if (key == "exploits_path") {
                const rots::json::JsonResult<std::string> parsed = nested_reader.parse_string();
                return rots::json::assign_parsed(parsed, link->exploits_path);
            }
            return nested_reader.skip_value();
        });
    }

    rots::json::JsonStatus parse_character_link_array(rots::json::JsonReader& reader, std::vector<CharacterLinkReference>* links)
    {
        if (links == nullptr) {
            return rots::json::JsonStatus::failure(rots::json::JsonError {
                rots::json::JsonErrorCode::INVALID_ARGUMENT,
                "Character link output parameter must not be null." });
        }

        links->clear();
        return reader.parse_array([links](rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
            CharacterLinkReference link;
            const rots::json::JsonStatus link_status = parse_character_link(nested_reader, &link);
            if (!link_status) {
                return link_status;
            }
            links->push_back(link);
            return rots::json::json_ok();
        });
    }

    rots::json::JsonStatus parse_account_property(std::string_view key, rots::json::JsonReader& reader, AccountData* account)
    {
        if (key == "version") {
            const rots::json::JsonResult<int> parsed = reader.parse_integer();
            return rots::json::assign_parsed(parsed, account->version);
        }

        if (key == "account_name") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->account_name);
        }

        if (key == "normalized_email") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->normalized_email);
        }

        if (key == "password_hash") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->password_hash);
        }

        if (key == "password_salt") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->password_salt);
        }

        if (key == "characters") {
            const rots::json::JsonResult<std::vector<std::string>> parsed = reader.parse_string_array();
            return rots::json::assign_parsed(parsed, account->characters);
        }

        if (key == "character_links") {
            return parse_character_link_array(reader, &account->character_links);
        }

        if (key == "email_verified") {
            const rots::json::JsonResult<bool> parsed = reader.parse_bool();
            return rots::json::assign_parsed(parsed, account->email_verified);
        }

        if (key == "email_verified_by") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->email_verified_by);
        }

        if (key == "email_verified_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->email_verified_at);
        }

        if (key == "verification_code_hash") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->verification_code_hash);
        }

        if (key == "verification_code_sent_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->verification_code_sent_at);
        }

        if (key == "verification_code_expires_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->verification_code_expires_at);
        }

        if (key == "verification_attempt_count") {
            const rots::json::JsonResult<int> parsed = reader.parse_integer();
            return rots::json::assign_parsed(parsed, account->verification_attempt_count);
        }

        if (key == "verification_last_attempt_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->verification_last_attempt_at);
        }

        if (key == "blocked") {
            const rots::json::JsonResult<bool> parsed = reader.parse_bool();
            return rots::json::assign_parsed(parsed, account->blocked);
        }

        if (key == "block_reason") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->block_reason);
        }

        if (key == "blocked_by") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->blocked_by);
        }

        if (key == "blocked_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->blocked_at);
        }

        if (key == "created_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->created_at);
        }

        if (key == "updated_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->updated_at);
        }

        if (key == "password_reset_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->password_reset_at);
        }

        if (key == "password_reset_by") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->password_reset_by);
        }

        if (key == "failed_login_count") {
            const rots::json::JsonResult<int> parsed = reader.parse_integer();
            return rots::json::assign_parsed(parsed, account->failed_login_count);
        }

        if (key == "failed_login_last_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->failed_login_last_at);
        }

        if (key == "failed_login_last_host") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->failed_login_last_host);
        }

        if (key == "password_reset_code_hash") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->password_reset_code_hash);
        }

        if (key == "password_reset_code_sent_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->password_reset_code_sent_at);
        }

        if (key == "password_reset_code_expires_at") {
            const rots::json::JsonResult<long> parsed = reader.parse_long();
            return rots::json::assign_parsed(parsed, account->password_reset_code_expires_at);
        }

        if (key == "password_reset_attempt_count") {
            const rots::json::JsonResult<int> parsed = reader.parse_integer();
            return rots::json::assign_parsed(parsed, account->password_reset_attempt_count);
        }

        if (key == "roster_sort") {
            const rots::json::JsonResult<std::string> parsed = reader.parse_string();
            return rots::json::assign_parsed(parsed, account->roster_sort);
        }

        if (key == "preferences") {
            account->preferences.present = true;
            return reader.parse_object([account](std::string_view nested_key,
                                           rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
                if (nested_key == "flags") {
                    const rots::json::JsonResult<std::vector<std::string>> flag_names = nested_reader.parse_string_array();
                    if (!flag_names) {
                        return rots::json::JsonStatus::failure(*flag_names.error());
                    }
                    const std::vector<std::string>& names = *flag_names.value();
                    long flags = 0;
                    std::string decode_error;
                    if (!character_json::decode_preference_flags(names, &flags, &decode_error, /*skip_unknown_names=*/true)) {
                        return rots::json::callback_failure(decode_error);
                    }
                    account->preferences.preference_flags = flags & PPC_PRF_MASK;
                    return rots::json::json_ok();
                }

                if (nested_key == "colors") {
                    std::string color_error;
                    if (!character_json::parse_color_slots_object(&nested_reader,
                            account->preferences.colors, account->preferences.color_settings, &color_error,
                            /*skip_unknown_keys=*/true)) {
                        return rots::json::callback_failure(color_error);
                    }
                    return rots::json::json_ok();
                }
                return nested_reader.skip_value();
            });
        }

        return reader.skip_value();
    }
} // namespace

std::string account_bucket_for_name(const std::string& name)
{
    const std::string normalized_name = normalize_account_name(name);
    return std::string(rots::storage_keys::player_folder(normalized_name));
}

std::string account_file_path(const std::string& root_directory, const std::string& account_name)
{
    return account_file_path_from_email(root_directory, account_name);
}

std::string legacy_player_file_path(const std::string& root_directory, const std::string& character_name)
{
    const std::string normalized_name = normalize_account_name(character_name);
    return root_directory + "/players/" + account_bucket_for_name(normalized_name) + "/" + normalized_name;
}

std::string legacy_object_file_path(const std::string& root_directory, const std::string& character_name)
{
    const std::string normalized_name = normalize_account_name(character_name);
    return root_directory + "/plrobjs/" + account_bucket_for_name(normalized_name) + "/" + normalized_name + rots::storage_keys::LEGACY_INVENTORY_SUFFIX;
}

std::string legacy_exploits_file_path(const std::string& root_directory, const std::string& character_name)
{
    const std::string normalized_name = normalize_account_name(character_name);
    return root_directory + "/exploits/" + account_bucket_for_name(normalized_name) + "/" + normalized_name + rots::storage_keys::LEGACY_EXPLOITS_SUFFIX;
}

std::string serialize_account_to_json(const AccountData& account)
{
    std::ostringstream output;
    output << "{\n";
    output << "  \"version\": " << account.version << ",\n";
    output << "  \"account_name\": \"" << rots::json::escape_json_string(account.account_name) << "\",\n";
    output << "  \"normalized_email\": \"" << rots::json::escape_json_string(account.normalized_email) << "\",\n";
    output << "  \"password_hash\": \"" << rots::json::escape_json_string(account.password_hash) << "\",\n";
    output << "  \"password_salt\": \"" << rots::json::escape_json_string(account.password_salt) << "\",\n";
    output << "  \"characters\": [";
    for (size_t index = 0; index < account.characters.size(); ++index) {
        if (index > 0)
            output << ", ";
        output << "\"" << rots::json::escape_json_string(account.characters[index]) << "\"";
    }
    output << "],\n";
    output << "  \"character_links\": [";
    for (size_t index = 0; index < account.character_links.size(); ++index) {
        const AccountData::CharacterLinkReference& link = account.character_links[index];
        if (index > 0)
            output << ", ";
        output << "{";
        output << "\"character_name\": \"" << rots::json::escape_json_string(link.character_name) << "\", ";
        output << "\"character_path\": \"" << rots::json::escape_json_string(json_path_or_empty(link.character_path)) << "\", ";
        output << "\"object_path\": \"" << rots::json::escape_json_string(json_path_or_empty(link.object_path)) << "\", ";
        output << "\"exploits_path\": \"" << rots::json::escape_json_string(json_path_or_empty(link.exploits_path)) << "\"";
        output << "}";
    }
    output << "],\n";
    output << "  \"email_verified\": " << (account.email_verified ? "true" : "false") << ",\n";
    output << "  \"email_verified_by\": \"" << rots::json::escape_json_string(account.email_verified_by) << "\",\n";
    output << "  \"email_verified_at\": " << account.email_verified_at << ",\n";
    output << "  \"verification_code_hash\": \"" << rots::json::escape_json_string(account.verification_code_hash) << "\",\n";
    output << "  \"verification_code_sent_at\": " << account.verification_code_sent_at << ",\n";
    output << "  \"verification_code_expires_at\": " << account.verification_code_expires_at << ",\n";
    output << "  \"verification_attempt_count\": " << account.verification_attempt_count << ",\n";
    output << "  \"verification_last_attempt_at\": " << account.verification_last_attempt_at << ",\n";
    output << "  \"blocked\": " << (account.blocked ? "true" : "false") << ",\n";
    output << "  \"block_reason\": \"" << rots::json::escape_json_string(account.block_reason) << "\",\n";
    output << "  \"blocked_by\": \"" << rots::json::escape_json_string(account.blocked_by) << "\",\n";
    output << "  \"blocked_at\": " << account.blocked_at << ",\n";
    output << "  \"created_at\": " << account.created_at << ",\n";
    output << "  \"updated_at\": " << account.updated_at << ",\n";
    output << "  \"password_reset_at\": " << account.password_reset_at << ",\n";
    output << "  \"password_reset_by\": \"" << rots::json::escape_json_string(account.password_reset_by) << "\",\n";
    output << "  \"failed_login_count\": " << account.failed_login_count << ",\n";
    output << "  \"failed_login_last_at\": " << account.failed_login_last_at << ",\n";
    output << "  \"failed_login_last_host\": \"" << rots::json::escape_json_string(account.failed_login_last_host) << "\",\n";
    output << "  \"password_reset_code_hash\": \"" << rots::json::escape_json_string(account.password_reset_code_hash) << "\",\n";
    output << "  \"password_reset_code_sent_at\": " << account.password_reset_code_sent_at << ",\n";
    output << "  \"password_reset_code_expires_at\": " << account.password_reset_code_expires_at << ",\n";
    // Keep password_reset_attempt_count last (comma-less) so optional fields before it can be
    // omitted without leaving a trailing comma before '}'.
    output << "  \"roster_sort\": \"" << rots::json::escape_json_string(account.roster_sort) << "\",\n";
    if (account.preferences.present) {
        output << "  \"preferences\": {\"flags\": [";
        const std::vector<std::string> flag_names
            = character_json::encode_preference_flags(account.preferences.preference_flags & PPC_PRF_MASK);
        for (size_t index = 0; index < flag_names.size(); ++index) {
            if (index > 0)
                output << ", ";
            output << "\"" << rots::json::escape_json_string(flag_names[index]) << "\"";
        }
        output << "], \"colors\": {"
               << character_json::encode_color_slots_object(
                      account.preferences.colors, account.preferences.color_settings)
               << "}},\n";
    }
    output << "  \"password_reset_attempt_count\": " << account.password_reset_attempt_count << "\n";
    output << "}\n";
    return output.str();
}

bool deserialize_account_from_json(const std::string& json, AccountData* account, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    AccountData parsed_account;
    rots::json::JsonReader reader(json);
    const rots::json::JsonStatus root_status = reader.parse_root_object(
        [&parsed_account](std::string_view key, rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
            return parse_account_property(key, nested_reader, &parsed_account);
        });
    if (!root_status) {
        set_error(error_message, root_status.error()->message);
        return false;
    }

    if (parsed_account.version != ACCOUNT_SCHEMA_VERSION) {
        set_error(error_message, "Unsupported account schema version.");
        return false;
    }

    if (!is_valid_account_name(parsed_account.account_name, error_message))
        return false;

    parsed_account.account_name = normalize_account_name(parsed_account.account_name);
    parsed_account.normalized_email = normalize_email(parsed_account.normalized_email);
    for (std::string& character_name : parsed_account.characters) {
        if (!is_valid_character_name(character_name, error_message))
            return false;
        character_name = normalize_account_name(character_name);
    }
    for (AccountData::CharacterLinkReference& link : parsed_account.character_links) {
        if (!is_valid_character_name(link.character_name, error_message))
            return false;
        link.character_name = normalize_account_name(link.character_name);
    }
    sync_character_links_from_characters(&parsed_account);

    *account = std::move(parsed_account);
    set_error(error_message, "");
    return true;
}

bool write_account_file(const std::string& root_directory, const AccountData& account, std::string* error_message,
    bool* record_committed)
{
    if (!validate_identifier_for_path(account.account_name, "Account name", error_message))
        return false;
    if (!is_valid_email(account.normalized_email, error_message))
        return false;

    const std::string accounts_directory = root_directory + "/accounts";
    const std::string normalized_email = normalize_email(account.normalized_email);
    const std::string bucket_directory = accounts_directory + "/" + account_bucket_for_name(normalized_email);
    const std::string account_directory = account_directory_path_from_email(root_directory, normalized_email);
    const std::string final_path = account_file_path_from_email(root_directory, normalized_email);
    const std::string temp_path = final_path + ".tmp";
    const std::string legacy_flat_path = legacy_account_file_path_from_account_name(root_directory, account.account_name);

    std::string existing_account_path;
    const bool found_existing_account_path = find_account_file_path_by_account_name(root_directory, account.account_name, &existing_account_path, nullptr);

    if (!create_directory_if_missing(accounts_directory, error_message))
        return false;
    if (!create_directory_if_missing(bucket_directory, error_message))
        return false;
    if (!create_directory_if_missing(account_directory, error_message))
        return false;

    AccountData normalized_account = account;
    normalized_account.account_name = normalize_account_name(account.account_name);
    normalized_account.normalized_email = normalized_email;
    sync_character_links_from_characters(&normalized_account);
    for (AccountData::CharacterLinkReference& link : normalized_account.character_links) {
        link.character_name = normalize_account_name(link.character_name);
        link.character_path = character_json_file_name(link.character_name);
        const std::string expected_object_path = objects_json_file_name(link.character_name);
        // Normalizes only safe paths whose basename matches; any other stored object_path is kept
        // as-is so validate_account_owned_object_path keeps refusing it rather than repointing.
        if (!safe_relative_object_path_or_empty(link.object_path, expected_object_path).empty())
            link.object_path = expected_object_path;
    }

    // Validate existing target and retirement paths before opening the temp file so refusals
    // never leak a file descriptor or leave a stray .tmp file behind.
    if (path_exists(final_path)) {
        AccountData existing_account_at_target;
        std::string existing_read_error;
        if (!read_account_file_from_path(final_path, &existing_account_at_target, &existing_read_error)) {
            // Record post-boot unreadability for diagnostics without quarantining (quarantine drops
            // claims until reboot; see account_index::note_unreadable_at_runtime). A subsequent
            // successful write re-upserts the entry and clears this runtime mark.
            if (account_index_is_authoritative_for(root_directory)
                && account_index::note_unreadable_at_runtime(normalized_email,
                    existing_read_error.empty() ? "Account record could not be read." : existing_read_error)) {
                char log_buffer[MAX_STRING_LENGTH];
                std::snprintf(log_buffer, sizeof(log_buffer),
                    "Account record '%s' could not be read after boot: %s (the account is still indexed; `account index` lists it)",
                    final_path.c_str(),
                    existing_read_error.empty() ? "Account record could not be read." : existing_read_error.c_str());
                log(log_buffer);
                mudlog(log_buffer, BRF, LEVEL_IMMORT, TRUE);
            }
            set_error(error_message, "Existing account file could not be read safely.");
            return false;
        }

        if (normalize_account_name(existing_account_at_target.account_name) != normalized_account.account_name) {
            set_error(error_message, "Account storage path is already occupied by a different account.");
            return false;
        }
    }

    // Verify every path to be deleted after commit belongs to this account; refuse if a legacy
    // flat or stale path is unreadable or owned by a different account.
    const auto refuses_retirement_target = [&](const std::string& path) -> bool {
        if (path == final_path || !path_exists(path))
            return false;

        AccountData existing_record;
        std::string existing_error;
        if (!read_account_file_from_path(path, &existing_record, &existing_error)) {
            set_error(error_message, "Existing account file could not be read safely.");
            return true;
        }

        if (normalize_account_name(existing_record.account_name) != normalized_account.account_name) {
            set_error(error_message, "Account storage path is already occupied by a different account.");
            return true;
        }

        return false;
    };

    if (refuses_retirement_target(legacy_flat_path))
        return false;
    if (found_existing_account_path && refuses_retirement_target(existing_account_path))
        return false;

    FILE* file = open_secure_output_file(temp_path, error_message);
    if (file == nullptr)
        return false;

    const std::string json = serialize_account_to_json(normalized_account);

    const size_t written_length = std::fwrite(json.data(), sizeof(char), json.size(), file);
    const int close_result = std::fclose(file);
    if (written_length != json.size() || close_result != 0) {
        std::remove(temp_path.c_str());
        set_error(error_message, "Failed to write temporary account file '" + temp_path + "'.");
        return false;
    }

    if (std::rename(temp_path.c_str(), final_path.c_str()) != 0) {
        std::remove(temp_path.c_str());
        set_error(error_message, "Failed to move temporary account file into place: " + std::string(std::strerror(errno)));
        return false;
    }

    // The record is on disk from here on. Every step below can still fail, and the caller must not
    // undo its own half of the operation when one does.
    if (record_committed != nullptr)
        *record_committed = true;

    // Flush cache and upsert the index before retiring stale copies so a retirement failure cannot
    // leave caches or lookups out of sync with the committed account.json.
    if (account_cache::is_enabled())
        account_cache::invalidate_all();

    // Root-guarded since index paths belong to one tree; maintained even when index reads are off.
    if (account_index::matches_root(root_directory))
        account_index::upsert(normalized_account, final_path);

    if (found_existing_account_path && existing_account_path != final_path) {
        if (std::remove(existing_account_path.c_str()) != 0 && errno != ENOENT) {
            set_error(error_message, "Failed to retire stale account file '" + existing_account_path + "': " + std::strerror(errno));
            return false;
        }
    }

    if (legacy_flat_path != final_path && std::remove(legacy_flat_path.c_str()) != 0 && errno != ENOENT) {
        set_error(error_message, "Failed to retire legacy account file '" + legacy_flat_path + "': " + std::strerror(errno));
        return false;
    }

    set_error(error_message, "");
    return true;
}

bool read_account_file_uncached(const std::string& root_directory, const std::string& account_name, AccountData* account, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    std::string account_path;
    if (!find_account_file_path_by_account_name(root_directory, account_name, &account_path, error_message))
        return false;

    std::string read_error;
    if (read_account_file_from_path(account_path, account, &read_error)) {
        set_error(error_message, "");
        return true;
    }

    // Report post-boot unreadability under the indexed email key (mirrors the by-email read path).
    if (account_index_is_authoritative_for(root_directory)) {
        std::string record_key;
        if (account_index::find_email_by_account_name(account_name, &record_key, nullptr))
            note_unreadable_record_at_runtime(record_key, account_path, read_error);
    }
    set_error(error_message, read_error);
    return false;
}

bool read_account_file(const std::string& root_directory, const std::string& account_name, AccountData* account, std::string* error_message)
{
    // Route through account_cache when enabled; its backing resolver is read_account_file_uncached.
    if (account_cache::is_enabled())
        return account_cache::read_account_file_cached(root_directory, account_name, account, error_message);
    return read_account_file_uncached(root_directory, account_name, account, error_message);
}

bool read_account_file_by_email(const std::string& root_directory, const std::string& email, AccountData* account, std::string* error_message)
{
    if (!is_valid_email(email, error_message))
        return false;

    return find_account_by_email_internal(root_directory, email, account, error_message);
}

bool read_account_file_by_identifier(const std::string& root_directory, const std::string& identifier, AccountData* account, std::string* error_message)
{
    if (identifier.find('@') != std::string::npos)
        return read_account_file_by_email(root_directory, identifier, account, error_message);

    return read_account_file(root_directory, identifier, account, error_message);
}

bool for_each_account_record_on_disk(const std::string& root_directory,
    const std::function<void(const AccountRecordOnDisk&)>& visitor,
    std::string* error_message)
{
    const std::string accounts_directory = root_directory + "/accounts";
    DIR* accounts_dir = opendir(accounts_directory.c_str());
    if (accounts_dir == nullptr) {
        set_error(error_message, "Failed to open accounts directory '" + accounts_directory + "': " + std::strerror(errno));
        return false;
    }

    int accounts_read_errno = 0;
    for (;;) {
        errno = 0;
        dirent* bucket_entry = readdir(accounts_dir);
        if (bucket_entry == nullptr) {
            accounts_read_errno = errno;
            break;
        }
        // Skip hidden dotfiles (matches classify_bucket_entry inside each bucket).
        if (bucket_entry->d_name[0] == '.')
            continue;

        const std::string bucket_path = accounts_directory + "/" + bucket_entry->d_name;

        // Emit unreadable buckets as synthetic unreadable records keyed by bucket path so boot
        // accounting, `account index`, and creation guards all observe the failure consistently.
        const auto visit_unreadable_bucket = [&](const std::string& failure_reason) {
            AccountRecordOnDisk record;
            record.directory_entry_name = bucket_entry->d_name;
            record.record_path = bucket_path;
            record.directory_layout = false;
            record.parsed = false;
            record.unreadable_bucket = true;
            record.failure_reason = failure_reason;
            visitor(record);
        };

        struct stat bucket_info { };
        if (stat(bucket_path.c_str(), &bucket_info) != 0) {
            // Ignore ENOENT (entry vanished after readdir); treat any other stat error (e.g.,
            // EACCES) as an unreadable bucket so lost permissions cannot produce an empty index.
            if (errno == ENOENT)
                continue;
            visit_unreadable_bucket("Failed to stat account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            continue;
        }
        if (!S_ISDIR(bucket_info.st_mode))
            continue;

        DIR* bucket_dir = opendir(bucket_path.c_str());
        if (bucket_dir == nullptr) {
            visit_unreadable_bucket("Failed to open account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            continue;
        }

        // Clear errno before each readdir() because loop-body stat/read calls overwrite it.
        int bucket_read_errno = 0;
        for (;;) {
            errno = 0;
            dirent* account_entry = readdir(bucket_dir);
            if (account_entry == nullptr) {
                bucket_read_errno = errno;
                break;
            }
            // Use the shared classifier so litter is skipped and unreadable candidates are visited.
            const BucketEntryClassification classification = classify_bucket_entry(bucket_path, account_entry->d_name);
            if (classification.kind == BucketEntryKind::NotARecord)
                continue;

            AccountRecordOnDisk record;
            record.directory_entry_name = account_entry->d_name;
            record.record_path = classification.record_path;
            record.directory_layout = classification.directory_layout;

            if (classification.kind == BucketEntryKind::Unreadable) {
                record.parsed = false;
                record.failure_reason = classification.failure_reason;
                visitor(record);
                continue;
            }

            AccountData parsed_account;
            std::string read_error;
            if (read_account_file_from_path(classification.record_path, &parsed_account, &read_error)) {
                record.parsed = true;
                record.account = std::move(parsed_account);
            } else {
                record.parsed = false;
                // Guarantee a non-empty diagnostic for logs and `account index`.
                record.failure_reason = read_error.empty() ? "Account record could not be read." : read_error;
            }

            visitor(record);
        }

        closedir(bucket_dir);

        // Report mid-directory readdir errors after visiting whatever records were already read.
        if (bucket_read_errno != 0)
            visit_unreadable_bucket("Failed to read account bucket directory '" + bucket_path + "': " + std::strerror(bucket_read_errno));
    }

    closedir(accounts_dir);
    if (accounts_read_errno != 0) {
        // Reading accounts/ itself failed, so an unknown set of buckets was missed.
        set_error(error_message, "Failed to read accounts directory '" + accounts_directory + "': " + std::strerror(accounts_read_errno));
        return false;
    }
    set_error(error_message, "");
    return true;
}

std::string account_index_quarantine_key(const AccountRecordOnDisk& record)
{
    if (record.directory_layout) {
        // Normalize email-shaped directory names; path-shaped fallbacks below stay unnormalized.
        return normalize_email(record.directory_entry_name);
    }
    if (record.parsed) {
        // Parsed legacy flat records with no usable email fall through to record_path below.
        const std::string email = normalize_email(record.account.normalized_email);
        if (!email.empty())
            return email;
    }
    return record.record_path;
}

std::string account_character_directory(const std::string& root_directory, const std::string& account_name, const std::string&)
{
    const std::string account_storage_key = resolve_account_storage_key(root_directory, account_name);
    if (account_storage_key.empty())
        return root_directory + "/accounts/" + std::string(kInvalidAccountDirectoryName);
    return root_directory + "/accounts/" + account_bucket_for_name(account_storage_key) + "/" + account_storage_key;
}

bool is_invalid_account_storage_directory(const std::string& directory_path)
{
    const size_t separator = directory_path.find_last_of('/');
    const std::string leaf = (separator == std::string::npos) ? directory_path : directory_path.substr(separator + 1);
    return leaf == kInvalidAccountDirectoryName;
}

std::string account_character_snapshot_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name)
{
    return account_character_directory(root_directory, account_name, character_name) + "/" + character_asset_slug(character_name) + rots::storage_keys::MIGRATION_SUFFIX;
}

std::string account_character_player_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name)
{
    return account_character_directory(root_directory, account_name, character_name) + "/" + character_json_file_name(character_name);
}

std::string account_character_object_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name)
{
    return account_character_directory(root_directory, account_name, character_name) + "/" + objects_json_file_name(character_name);
}

std::string account_character_exploits_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name)
{
    return account_character_directory(root_directory, account_name, character_name) + "/" + exploits_json_file_name(character_name);
}

bool read_text_file(const std::string& path, std::string* contents, std::string* error_message)
{
    if (contents == nullptr) {
        set_error(error_message, "Text-file output parameter must not be null.");
        return false;
    }

    FILE* file = std::fopen(path.c_str(), "r");
    if (file == nullptr) {
        set_error(error_message, "Failed to open file '" + path + "': " + std::strerror(errno));
        return false;
    }

    std::string text;
    char buffer[1024];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            text.append(buffer, bytes_read);

        if (bytes_read < sizeof(buffer)) {
            if (std::ferror(file)) {
                std::fclose(file);
                set_error(error_message, "Failed to read file '" + path + "'.");
                return false;
            }
            break;
        }
    }

    std::fclose(file);
    *contents = std::move(text);
    set_error(error_message, "");
    return true;
}

bool write_text_file_atomically(const std::string& path, const std::string& text, std::string* error_message)
{
    const std::string temp_path = path + ".tmp";
    FILE* file = open_secure_output_file(temp_path, error_message);
    if (file == nullptr)
        return false;

    // The reason is read where the call failed: the cleanup below (fclose, remove) sets errno too,
    // and "no space left on device" is what whoever reads the error needs to see.
    errno = 0;
    const size_t written_length = std::fwrite(text.data(), sizeof(char), text.size(), file);
    int write_errno = written_length != text.size() ? errno : 0;
    errno = 0;
    const int close_result = std::fclose(file);
    if (close_result != 0 && write_errno == 0)
        write_errno = errno;
    if (written_length != text.size() || close_result != 0) {
        std::remove(temp_path.c_str());
        set_error(error_message, "Failed to write temporary file '" + temp_path + "'"
            + (write_errno != 0 ? ": " + std::string(std::strerror(write_errno)) : std::string(".")));
        return false;
    }

    if (std::rename(temp_path.c_str(), path.c_str()) != 0) {
        const int rename_errno = errno;
        std::remove(temp_path.c_str());
        set_error(error_message, "Failed to move temporary file into place: " + std::string(std::strerror(rename_errno)));
        return false;
    }

    set_error(error_message, "");
    return true;
}

} // namespace account
