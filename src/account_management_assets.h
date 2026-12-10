#ifndef ACCOUNT_MANAGEMENT_ASSETS_H
#define ACCOUNT_MANAGEMENT_ASSETS_H

#include "account_management_types.h"

namespace account {

// Writes stored_character to account_name's character file atomically. Returns false and
// populates error_message (if non-null) if validation or writing fails.
bool write_account_character_file(const std::string& root_directory, const std::string& account_name, const char_file_u& stored_character, std::string* error_message = nullptr);

// Writes stored_character to character_name's owning account. Returns true without writing when
// character_name is not linked to any account.
bool write_linked_character_file(const std::string& root_directory, const std::string& character_name, const char_file_u& stored_character, std::string* error_message = nullptr);

// Reads character_name's character data under account_name into *stored_character.
// Returns false if stored_character is null or the record cannot be read.
bool read_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, char_file_u* stored_character, std::string* error_message = nullptr);

// Checks whether character_name's character file exists under account_name and stores the result
// in *exists. Returns false if exists is null or the check fails.
bool inspect_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// The same two reads, for a caller that already holds the account record. The name-taking forms
// above are exactly these preceded by read_account_file(root, account_name) -- a lookup that the
// boot index walker must not perform, because it runs while the index it would consult is still
// being built. Everything else should keep using the name-taking forms.
bool read_account_character_file_from_record(const std::string& root_directory, const AccountData& account, const std::string& character_name, char_file_u* stored_character, std::string* error_message = nullptr);
bool inspect_account_character_file_from_record(const std::string& root_directory, const AccountData& account, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Returns true if character_name's character file exists under account_name, or false if absent
// or on error (check error_message to distinguish).
bool account_character_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's character file under account_name if present; succeeds if absent.
bool remove_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Writes character_name's saved objects from binary object_bytes under account_name.
bool write_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& object_bytes, std::string* error_message = nullptr);

// Writes an empty default object save for character_name under account_name.
bool write_default_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Writes binary object_bytes to character_name's owning account, tolerating legacy idle-out
// saves. Returns true without writing when character_name is not linked to any account.
bool write_linked_character_object_file(const std::string& root_directory, const std::string& character_name, const std::string& object_bytes, std::string* error_message = nullptr);

// Reads character_name's saved objects into *object_bytes in legacy binary format. When
// schema_version is non-null, it receives the file's objects_json schema version.
// Returns false if object_bytes is null or reading/encoding fails.
bool read_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* object_bytes, std::string* error_message = nullptr, int* schema_version = nullptr);

// Checks whether character_name's object file exists under account_name and stores the result in
// *exists. Returns false if exists is null or the check fails.
bool inspect_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Returns true if character_name's object file exists under account_name, or false if absent or
// on error (check error_message to distinguish).
bool account_object_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's object file under account_name if present; succeeds if absent.
bool remove_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Writes character_name's exploit records under account_name.
bool write_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::vector<exploit_record>& records, std::string* error_message = nullptr);

// Writes an empty default exploit history for character_name under account_name.
bool write_default_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Writes records to character_name's owning account. Returns true without writing when unlinked.
bool write_linked_character_exploit_file(const std::string& root_directory, const std::string& character_name, const std::vector<exploit_record>& records, std::string* error_message = nullptr);

// Reads character_name's exploit records under account_name into *records. Returns false if
// records is null or reading fails.
bool read_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::vector<exploit_record>* records, std::string* error_message = nullptr);

// Checks whether character_name's exploit file exists under account_name and stores the result in
// *exists. Returns false if exists is null or the check fails.
bool inspect_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Returns true if character_name's exploit file exists under account_name, or false if absent or
// on error (check error_message to distinguish).
bool account_exploit_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's exploit file under account_name if present; succeeds if absent.
bool remove_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes stale legacy runtime support files for character_name if present; succeeds if absent.
bool clear_account_character_runtime_support_files(const std::string& root_directory, const std::string& character_name, std::string* error_message = nullptr);

// Decodes snapshot's payload into *contents. Returns false if contents is null, the snapshot is
// absent, or decoding fails.
bool decode_snapshot_content(const LegacyAssetSnapshot& snapshot, std::string* contents, std::string* error_message = nullptr);

} // namespace account

#endif
