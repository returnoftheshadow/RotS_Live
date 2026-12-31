#ifndef ACCOUNT_MANAGEMENT_STORED_PATHS_H
#define ACCOUNT_MANAGEMENT_STORED_PATHS_H

#include "account_management_types.h"

#include <string>

// Where an account keeps its record and its characters' files, and which of the file names stored
// in a record may be used. For the account sources; other callers use the paths in
// account_management_storage.h.
namespace account {

// Whether value is a valid account name and so safe in a path. A failure reason starts with
// identifier_label, e.g. "Account name".
bool validate_identifier_for_path(const std::string& value, const char* identifier_label, std::string* error_message);

// Returns character_name as its file names spell it.
std::string character_asset_slug(const std::string& character_name);

// Return the file name of character_name's character, objects and exploits JSON.
std::string character_json_file_name(const std::string& character_name);
std::string objects_json_file_name(const std::string& character_name);
std::string exploits_json_file_name(const std::string& character_name);

// Returns <root>/accounts/<bucket>/<normalized_email>.
std::string account_directory_path_from_email(const std::string& root_directory, const std::string& email);

// Returns the path of account.json in account_directory_path_from_email's directory.
std::string account_file_path_from_email(const std::string& root_directory, const std::string& email);

// Returns the storage directory directly from account.normalized_email without re-resolving
// by name, or <root>/accounts/__invalid_account__ if normalized_email is empty. Before writing
// there, call refuse_invalid_account_storage_directory.
std::string account_record_directory(const std::string& root_directory, const AccountData& account);

// Returns true (setting error_message) if account_directory is the invalid-account sentinel,
// refusing writes to paths that boot walks and lookups never visit.
bool refuse_invalid_account_storage_directory(const std::string& account_directory,
    const std::string& account_name, std::string* error_message);

// Returns the matching CharacterLinkReference for character_name (case-insensitive), or null.
AccountData::CharacterLinkReference* find_character_link_reference(AccountData* account, const std::string& character_name);
const AccountData::CharacterLinkReference* find_character_link_reference(const AccountData& account, const std::string& character_name);

// Normalizes existing character_links, populates missing default paths, and adds link entries
// for any character in account->characters that does not yet have one.
void sync_character_links_from_characters(AccountData* account);

// Returns the full on-disk path for character_name's character JSON under account. This and the
// next two paths lie in account_record_directory, so its rule for writing holds for them too.
std::string resolved_character_path(const AccountData& account, const std::string& root_directory, const std::string& character_name);

// Returns the full path for character_name's objects JSON, using link->object_path if set. The
// stored path is not checked: call validate_account_owned_object_path first.
std::string resolved_object_path(const AccountData& account, const std::string& root_directory, const std::string& character_name);

// Returns the full path for character_name's exploits JSON, using link->exploits_path if set. The
// stored path is not checked: call validate_account_owned_exploits_path first.
std::string resolved_exploits_path(const AccountData& account, const std::string& root_directory, const std::string& character_name);

// Returns object_path if it is a safe relative path (no leading '/', no '\\' or ':' in any
// folder segment, and no empty/'.'/'..' segments) whose basename matches expected_basename
// (expected_basename must be non-empty, not '.' or '..', and contain no '/', '\\', or ':');
// otherwise returns "".
std::string safe_relative_object_path_or_empty(const std::string& object_path, const std::string& expected_basename);

// Verifies that character_name's stored object_path (if set) passes safe relative validation.
bool validate_account_owned_object_path(const AccountData& account, const std::string& character_name, std::string* error_message);

// Verifies that character_name's stored character_path (if set) matches the canonical name.
bool validate_account_owned_character_path(const AccountData& account, const std::string& character_name, std::string* error_message);

// Verifies that character_name's stored exploits_path (if set) matches the canonical name.
bool validate_account_owned_exploits_path(const AccountData& account, const std::string& character_name, std::string* error_message);

} // namespace account

#endif
