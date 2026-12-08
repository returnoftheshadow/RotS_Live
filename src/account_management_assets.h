#ifndef ACCOUNT_MANAGEMENT_ASSETS_H
#define ACCOUNT_MANAGEMENT_ASSETS_H

#include "account_management_types.h"

namespace account {

// Validates stored_character, writes its account-native character JSON atomically under
// account_name, and invalidates its roster cache entry. Refuses to write if the account has no
// resolvable storage directory or if duplicate named skill/talk keys would fail read-back.
bool write_account_character_file(const std::string& root_directory, const std::string& account_name, const char_file_u& stored_character, std::string* error_message = nullptr);

// Writes stored_character to character_name's owning account. Returns true without writing when
// character_name is not linked to any account.
bool write_linked_character_file(const std::string& root_directory, const std::string& character_name, const char_file_u& stored_character, std::string* error_message = nullptr);

// Reads and deserializes character_name's account-native character JSON into *stored_character.
// Returns false if stored_character is null or the account or file cannot be read.
bool read_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, char_file_u* stored_character, std::string* error_message = nullptr);

// Checks whether character_name's account-native character JSON exists and writes the result to
// *exists. Returns false on null exists, unreadable account, invalid path, or non-ENOENT stat
// error.
bool inspect_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Same as read_account_character_file and inspect_account_character_file, using an already loaded
// AccountData instead of calling read_account_file. Use these during boot index construction, when
// the index is not yet built.
bool read_account_character_file_from_record(const std::string& root_directory, const AccountData& account, const std::string& character_name, char_file_u* stored_character, std::string* error_message = nullptr);
bool inspect_account_character_file_from_record(const std::string& root_directory, const AccountData& account, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Convenience wrapper around inspect_account_character_file. Returns false both when absent and
// when inspection fails (check error_message to distinguish).
bool account_character_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's account-native character JSON if present; succeeds on ENOENT.
bool remove_account_character_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Strictly decodes legacy binary object_bytes and writes character_name's account-native object
// JSON atomically under account_name.
bool write_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& object_bytes, std::string* error_message = nullptr);

// Writes an empty default account-native object JSON (RENT_CRASH) for character_name.
bool write_default_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Decodes binary object_bytes (tolerating a missing follower section from idle-out saves) and
// writes it to character_name's owning account. Returns true without writing when unlinked.
bool write_linked_character_object_file(const std::string& root_directory, const std::string& character_name, const std::string& object_bytes, std::string* error_message = nullptr);

// Reads character_name's account-native object JSON and encodes it into *object_bytes in legacy
// binary format. When schema_version is non-null, writes the file's objects_json schema version.
// Returns false if object_bytes is null or reading/encoding fails.
bool read_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* object_bytes, std::string* error_message = nullptr, int* schema_version = nullptr);

// Checks whether character_name's account-native object JSON exists and writes the result to
// *exists. Returns false on null exists, unreadable account, invalid path, or non-ENOENT stat
// error.
bool inspect_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Convenience wrapper around inspect_account_object_file. Returns false both when absent and on
// error (check error_message to distinguish).
bool account_object_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's account-native object JSON if present; succeeds on ENOENT.
bool remove_account_object_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Serializes records and writes character_name's account-native exploits JSON atomically.
bool write_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::vector<exploit_record>& records, std::string* error_message = nullptr);

// Writes an empty default account-native exploits JSON for character_name.
bool write_default_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Writes records to character_name's owning account. Returns true without writing when unlinked.
bool write_linked_character_exploit_file(const std::string& root_directory, const std::string& character_name, const std::vector<exploit_record>& records, std::string* error_message = nullptr);

// Reads and deserializes character_name's account-native exploits JSON into *records. Returns
// false if records is null or reading/parsing fails.
bool read_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::vector<exploit_record>* records, std::string* error_message = nullptr);

// Checks whether character_name's account-native exploits JSON exists and writes the result to
// *exists. Returns false on null exists, unreadable account, invalid path, or non-ENOENT stat
// error.
bool inspect_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, bool* exists, std::string* error_message = nullptr);

// Convenience wrapper around inspect_account_exploit_file. Returns false both when absent and on
// error (check error_message to distinguish).
bool account_exploit_file_exists(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes character_name's account-native exploits JSON if present; succeeds on ENOENT.
bool remove_account_exploit_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, std::string* error_message = nullptr);

// Removes stale legacy .obj and .exploits files for character_name if present; succeeds on ENOENT.
bool clear_account_character_runtime_support_files(const std::string& root_directory, const std::string& character_name, std::string* error_message = nullptr);

// Decodes snapshot's hex-encoded payload into *contents. Returns false if contents is null,
// snapshot.present is false, encoding is unsupported, or hex decoding fails.
bool decode_snapshot_content(const LegacyAssetSnapshot& snapshot, std::string* contents, std::string* error_message = nullptr);

} // namespace account

#endif
