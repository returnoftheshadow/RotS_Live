#ifndef ACCOUNT_MANAGEMENT_STORAGE_H
#define ACCOUNT_MANAGEMENT_STORAGE_H

#include "account_management_types.h"

#include <functional>
#include <string>

namespace account {

// Sentinel leaf directory returned by account_character_directory() and account_record_directory()
// when an account's storage key cannot be resolved.
// - Not a real account directory: nothing reads files here back as character data (the boot walk
//   would only misread them as unparseable flat account records and quarantine them).
// - All write paths must check is_invalid_account_storage_directory() and refuse to write.
constexpr const char* kInvalidAccountDirectoryName = "__invalid_account__";

// True when `directory_path` names the sentinel above. Callers about to WRITE must refuse; callers
// merely reading get a path that does not exist, which is harmless.
bool is_invalid_account_storage_directory(const std::string& directory_path);

// Maps name to its storage bucket directory name.
std::string account_bucket_for_name(const std::string& name);

// Returns the legacy flat player file path: <root>/players/<bucket>/<normalized_name>.
std::string legacy_player_file_path(const std::string& root_directory, const std::string& character_name);

// Returns the legacy object file path: <root>/plrobjs/<bucket>/<normalized_name>.obj.
std::string legacy_object_file_path(const std::string& root_directory, const std::string& character_name);

// Returns the legacy exploits file path: <root>/exploits/<bucket>/<normalized_name>.exploits.
std::string legacy_exploits_file_path(const std::string& root_directory, const std::string& character_name);

// Returns <root>/accounts/<bucket>/<normalized_email>/account.json. Treats account_name as the
// email storage key directly without performing an account-name lookup.
std::string account_file_path(const std::string& root_directory, const std::string& account_name);

// Resolves account_name to its storage directory, or <root>/accounts/__invalid_account__ when
// unresolvable. The character_name parameter is unused.
std::string account_character_directory(const std::string& root_directory, const std::string& account_name, const std::string& character_name);

// Returns <account_dir>/<normalized_character>.migration.json under account_character_directory.
std::string account_character_snapshot_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name);

// Returns <account_dir>/<normalized_character>.character.json under account_character_directory.
std::string account_character_player_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name);

// Returns <account_dir>/<normalized_character>.objects.json under account_character_directory.
std::string account_character_object_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name);

// Returns <account_dir>/<normalized_character>.exploits.json under account_character_directory.
std::string account_character_exploits_path(const std::string& root_directory, const std::string& account_name, const std::string& character_name);

// Serializes account to its on-disk JSON representation.
std::string serialize_account_to_json(const AccountData& account);

// Parses account JSON into *account. Returns false if account is null or validation fails.
bool deserialize_account_from_json(const std::string& json, AccountData* account, std::string* error_message = nullptr);

// Atomically writes account to disk and updates account storage state.
// When record_committed is non-null, sets *record_committed = true once account.json reaches its
// final path; post-commit cleanup can still fail and return false, so callers must not roll back
// their own moves once *record_committed is true.
bool write_account_file(const std::string& root_directory, const AccountData& account, std::string* error_message = nullptr,
    bool* record_committed = nullptr);

// Loads the account record for account_name into *account (may use the account cache).
bool read_account_file(const std::string& root_directory, const std::string& account_name, AccountData* account, std::string* error_message = nullptr);

// Loads the account record for account_name directly from disk into *account, bypassing the cache.
bool read_account_file_uncached(const std::string& root_directory, const std::string& account_name, AccountData* account, std::string* error_message = nullptr);

// Loads the account record for email into *account.
bool read_account_file_by_email(const std::string& root_directory, const std::string& email, AccountData* account, std::string* error_message = nullptr);

// Loads an account record into *account by email address or account name.
bool read_account_file_by_identifier(const std::string& root_directory, const std::string& identifier, AccountData* account, std::string* error_message = nullptr);

// One account record found on disk, in either supported layout.
struct AccountRecordOnDisk {
    // The bucket entry name: "<email>" for the directory layout, "<name>.json" for the legacy flat
    // one.
    std::string directory_entry_name;
    // Full path of the JSON actually read (or the unreadable bucket/entry path on error).
    std::string record_path;
    // Whether the record parsed. When false, `account` is meaningless and failure_reason says why.
    bool parsed = false;
    // True for directory layout (<email>/account.json), false for legacy flat layout (<name>.json).
    bool directory_layout = false;
    // True when this "record" is really a bucket DIRECTORY that would not open. It stands in for an
    // unknown number of real accounts, so callers must not treat it as one missing record.
    bool unreadable_bucket = false;
    // Parsed account data; valid only when parsed is true.
    AccountData account;
    // Non-empty diagnostic describing why the record or bucket failed when parsed is false.
    std::string failure_reason;
};

// Walks accounts/ and visits every record in either layout, parsed or not. Visits one record at a
// time rather than returning them all: at boot this runs over every account on the box, and holding
// every parsed AccountData at once would be a real memory spike on a machine that already swaps.
// Returns false only when the accounts directory itself cannot be read; an individual bad record is
// reported to the visitor with parsed == false, never as a failure of the walk.
bool for_each_account_record_on_disk(const std::string& root_directory,
    const std::function<void(const AccountRecordOnDisk&)>& visitor,
    std::string* error_message = nullptr);

// Returns the canonical index/quarantine key for an on-disk record:
// - Directory layout (parsed or not): normalized directory_entry_name (the email).
// - Parsed legacy flat record with non-empty email: normalized account email.
// - Unparsed or emailless legacy flat record, or unreadable bucket: record_path.
// Both boot indexing and creation guards must use this helper so keys never diverge.
std::string account_index_quarantine_key(const AccountRecordOnDisk& record);

// Serializes migration to JSON, omitting player_file so legacy password/host bytes are not stored.
std::string serialize_character_migration_to_json(const CharacterMigrationData& migration);

// Parses migration JSON into *migration. Returns false if migration is null or validation fails.
bool deserialize_character_migration_from_json(const std::string& json, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Read an entire text file into *contents (POSIX-backed). Exposed for stage-timing the
// LOAD pipeline's file-read step.
bool read_text_file(const std::string& path, std::string* contents, std::string* error_message);

// Atomic write: temp(path+".tmp") -> fwrite -> rename. Exposed for stage-timing the SAVE
// pipeline's disk-write step against a throwaway path.
bool write_text_file_atomically(const std::string& path, const std::string& text,
                                std::string* error_message);

} // namespace account

#endif
