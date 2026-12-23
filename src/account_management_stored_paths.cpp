#include "account_management_stored_paths.h"

#include "account_management_error_message.h"
#include "account_management_identity.h"
#include "account_management_storage.h"
#include "rots/storage_keys/player_paths.h"

namespace account {

namespace {
    using CharacterLinkReference = AccountData::CharacterLinkReference;

    // Fills any empty character/object/exploits paths on *link with default filenames.
    void populate_default_character_link_paths(CharacterLinkReference* link)
    {
        if (link == nullptr)
            return;

        const std::string normalized_character_name = normalize_account_name(link->character_name);
        if (normalized_character_name.empty())
            return;

        if (link->character_path.empty())
            link->character_path = character_json_file_name(normalized_character_name);
        if (link->object_path.empty())
            link->object_path = objects_json_file_name(normalized_character_name);
        if (link->exploits_path.empty())
            link->exploits_path = exploits_json_file_name(normalized_character_name);
    }
} // namespace

bool validate_identifier_for_path(const std::string& value, const char* identifier_label, std::string* error_message)
{
    if (!is_valid_account_name(value, error_message)) {
        if (error_message && !error_message->empty())
            *error_message = std::string(identifier_label) + " " + *error_message;
        return false;
    }

    return true;
}

std::string character_asset_slug(const std::string& character_name)
{
    return normalize_account_name(character_name);
}

std::string character_json_file_name(const std::string& character_name)
{
    return character_asset_slug(character_name) + rots::storage_keys::CHARACTER_SUFFIX;
}

std::string objects_json_file_name(const std::string& character_name)
{
    return character_asset_slug(character_name) + rots::storage_keys::INVENTORY_SUFFIX;
}

std::string exploits_json_file_name(const std::string& character_name)
{
    return character_asset_slug(character_name) + rots::storage_keys::EXPLOITS_SUFFIX;
}

std::string account_directory_path_from_email(const std::string& root_directory, const std::string& email)
{
    const std::string normalized_email = normalize_email(email);
    return root_directory + "/accounts/" + account_bucket_for_name(normalized_email) + "/" + normalized_email;
}

std::string account_file_path_from_email(const std::string& root_directory, const std::string& email)
{
    return account_directory_path_from_email(root_directory, email) + "/account.json";
}

std::string account_record_directory(const std::string& root_directory, const AccountData& account)
{
    const std::string account_storage_key = normalize_email(account.normalized_email);
    if (account_storage_key.empty())
        return root_directory + "/accounts/" + std::string(kInvalidAccountDirectoryName);
    return account_directory_path_from_email(root_directory, account_storage_key);
}

bool refuse_invalid_account_storage_directory(const std::string& account_directory,
    const std::string& account_name, std::string* error_message)
{
    if (!is_invalid_account_storage_directory(account_directory))
        return false;

    set_error(error_message,
        "Account '" + normalize_account_name(account_name) + "' has no resolvable storage key; refusing to write into '" + account_directory + "'.");
    return true;
}

CharacterLinkReference* find_character_link_reference(AccountData* account, const std::string& character_name)
{
    if (account == nullptr)
        return nullptr;

    const std::string normalized_character_name = normalize_account_name(character_name);
    for (CharacterLinkReference& link : account->character_links) {
        if (normalize_account_name(link.character_name) == normalized_character_name)
            return &link;
    }

    return nullptr;
}

const CharacterLinkReference* find_character_link_reference(const AccountData& account, const std::string& character_name)
{
    const std::string normalized_character_name = normalize_account_name(character_name);
    for (const CharacterLinkReference& link : account.character_links) {
        if (normalize_account_name(link.character_name) == normalized_character_name)
            return &link;
    }

    return nullptr;
}

void sync_character_links_from_characters(AccountData* account)
{
    if (account == nullptr)
        return;

    for (CharacterLinkReference& link : account->character_links) {
        link.character_name = normalize_account_name(link.character_name);
        populate_default_character_link_paths(&link);
    }

    for (const std::string& character_name : account->characters) {
        if (find_character_link_reference(account, character_name) != nullptr)
            continue;

        CharacterLinkReference link;
        link.character_name = normalize_account_name(character_name);
        populate_default_character_link_paths(&link);
        account->character_links.push_back(link);
    }
}

std::string resolved_character_path(const AccountData& account, const std::string& root_directory, const std::string& character_name)
{
    return account_record_directory(root_directory, account) + "/" + character_json_file_name(character_name);
}

std::string resolved_object_path(const AccountData& account, const std::string& root_directory, const std::string& character_name)
{
    const std::string account_directory = account_record_directory(root_directory, account);
    const CharacterLinkReference* link = find_character_link_reference(account, character_name);
    if (link != nullptr && !link->object_path.empty())
        return account_directory + "/" + link->object_path;
    return account_directory + "/" + objects_json_file_name(character_name);
}

std::string resolved_exploits_path(const AccountData& account, const std::string& root_directory, const std::string& character_name)
{
    const std::string account_directory = account_record_directory(root_directory, account);
    const CharacterLinkReference* link = find_character_link_reference(account, character_name);
    if (link != nullptr && !link->exploits_path.empty())
        return account_directory + "/" + link->exploits_path;
    return account_directory + "/" + exploits_json_file_name(character_name);
}

std::string safe_relative_object_path_or_empty(const std::string& object_path, const std::string& expected_basename)
{
    if (object_path.empty())
        return "";
    if (object_path[0] == '/' || object_path.find('\\') != std::string::npos)
        return "";

    size_t segment_start = 0;
    while (segment_start <= object_path.size()) {
        const size_t slash = object_path.find('/', segment_start);
        const size_t segment_end = (slash == std::string::npos) ? object_path.size() : slash;
        const std::string segment = object_path.substr(segment_start, segment_end - segment_start);
        if (segment.empty() || segment == "." || segment == "..")
            return "";
        if (slash == std::string::npos)
            break;
        segment_start = slash + 1;
    }

    const size_t last_slash = object_path.find_last_of('/');
    const std::string basename = (last_slash == std::string::npos) ? object_path : object_path.substr(last_slash + 1);
    if (basename != expected_basename)
        return "";

    return object_path;
}

bool validate_account_owned_object_path(const AccountData& account, const std::string& character_name, std::string* error_message)
{
    const CharacterLinkReference* link = find_character_link_reference(account, character_name);
    if (link == nullptr || link->object_path.empty()) {
        set_error(error_message, "");
        return true;
    }

    const std::string expected_path = objects_json_file_name(character_name);
    if (safe_relative_object_path_or_empty(link->object_path, expected_path).empty()) {
        set_error(error_message, "Stored object path did not match the expected account-owned object filename.");
        return false;
    }

    set_error(error_message, "");
    return true;
}

bool validate_account_owned_character_path(const AccountData& account, const std::string& character_name, std::string* error_message)
{
    const CharacterLinkReference* link = find_character_link_reference(account, character_name);
    if (link == nullptr || link->character_path.empty()) {
        set_error(error_message, "");
        return true;
    }

    const std::string expected_path = character_json_file_name(character_name);
    if (link->character_path != expected_path) {
        set_error(error_message, "Stored character path did not match the expected account-owned character filename.");
        return false;
    }

    set_error(error_message, "");
    return true;
}

bool validate_account_owned_exploits_path(const AccountData& account, const std::string& character_name, std::string* error_message)
{
    const CharacterLinkReference* link = find_character_link_reference(account, character_name);
    if (link == nullptr || link->exploits_path.empty()) {
        set_error(error_message, "");
        return true;
    }

    const std::string expected_path = exploits_json_file_name(character_name);
    if (link->exploits_path != expected_path) {
        set_error(error_message, "Stored exploits path did not match the expected account-owned exploits filename.");
        return false;
    }

    set_error(error_message, "");
    return true;
}

} // namespace account
