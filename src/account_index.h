#ifndef ACCOUNT_INDEX_H
#define ACCOUNT_INDEX_H

#include "account_management_types.h"

#include <cstddef>
#include <string>
#include <vector>

// In-memory index mapping account lookup keys (email, account name, character name) to record
// paths on disk. Stores keys only; account records themselves are still read from disk.
namespace account_index {

// Maximum unreadable or unparseable account records allowed before boot aborts.
// Counts only boot parse/read failures, not operator-misfiled or legacy quarantines reported by
// quarantined_count().
static constexpr std::size_t MAX_QUARANTINED_RECORDS_AT_BOOT = 10;

// One indexed account record. Quarantined entries remain in the table so their email cannot be
// overwritten by a new account registration.
struct Entry {
    // Normalized email address, or the record/bucket path for path-keyed quarantines (see
    // account_index_quarantine_key()).
    std::string normalized_email;
    // Filesystem path to the account record file.
    std::string record_path;
    // Normalized account name declared by the record (empty when quarantined).
    std::string normalized_account_name;
    // True when the record failed boot validation and lookups must refuse it.
    bool quarantined = false;
    // Human-readable reason the record was quarantined.
    std::string quarantine_reason;
    // Report-only flag set when a previously healthy record later fails to read; does not block
    // lookups or saves (see note_unreadable_at_runtime()).
    bool unreadable_at_runtime = false;
    // Human-readable reason recorded by note_unreadable_at_runtime().
    std::string unreadable_at_runtime_reason;
    // True when loaded from legacy accounts/<bucket>/<name>.json rather than directory layout.
    bool legacy_flat_layout = false;
};

// Indexes or refreshes all keys owned by `account` at `record_path`, replacing prior keys, except
// while the email is contested: then both records' claims are kept until the dispute clears.
// - Directory layout takes precedence over `legacy_flat_layout`: if a directory record is already
//   indexed under this email, a flat-layout upsert does not replace the entry.
// - Two distinct paths declaring different account names for the same email mark the email
//   contested; a subsequent upsert bringing the names into agreement clears contention.
// - There is deliberately no erase API: nothing deletes an account record or changes its email.
//   Adding either requires an erase path first, or the index serves a removed file's path and the
//   "No account exists for that email address." text interpre.cpp compares against is never
//   produced.
void upsert(const account::AccountData& account, const std::string& record_path,
    bool legacy_flat_layout = false);

// Marks an already-indexed, non-quarantined record as unreadable at runtime for reporting.
// - Takes an exact record key (not re-normalized); never creates entries or alters lookups.
// - Returns true only on the first transition to unreadable so callers log once.
bool note_unreadable_at_runtime(const std::string& record_key, const std::string& reason);

// Clears the runtime-unreadable mark on `record_key` after a subsequent successful read.
// Takes an exact record key (not re-normalized). Returns true if a mark was cleared.
bool clear_unreadable_at_runtime(const std::string& record_key);

// Returns all non-quarantined entries currently marked unreadable at runtime.
std::vector<Entry> unreadable_at_runtime_entries();
// Returns the number of non-quarantined entries currently marked unreadable at runtime.
std::size_t unreadable_at_runtime_count();

// Marks a record unusable in memory without modifying any files on disk.
// - Withdraws the record's account-name and character claims, clears email contention, and keeps
//   the key occupied so new registrations cannot overwrite the unreadable record.
// - `normalized_email` is used verbatim (never re-normalized) because callers pass either a
//   normalized email or a case-sensitive path from account_index_quarantine_key().
// - If a healthy record with a different path already holds the key, files the quarantine under
//   `record_path` instead so the healthy record stays resolvable.
void quarantine(const std::string& normalized_email, const std::string& record_path,
    const std::string& reason);

// Resolves `email` to its record path.
// Returns false and sets `*error_message` (when non-null) if missing, quarantined, or contested.
bool find_path_by_email(const std::string& email, std::string* record_path,
    std::string* error_message);

// Resolves `account_name` to its record path.
// Returns false and sets `*error_message` (when non-null) if unknown, quarantined, ambiguous, or
// if the resolved email is contested.
bool find_path_by_account_name(const std::string& account_name, std::string* record_path,
    std::string* error_message);

// Resolves `character_name` to its owning account's normalized email and (when non-null)
// normalized account name.
// - Returns false with an empty `*error_message` when unlinked, or a non-empty `*error_message`
//   when ambiguous or quarantined.
bool find_owner_email_by_character(const std::string& character_name, std::string* owner_email,
    std::string* error_message, std::string* owner_account_name = nullptr);

// Resolves `account_name` to the normalized email that keys its storage record.
// Returns false and sets `*error_message` (when non-null) if unknown, quarantined, or ambiguous.
bool find_email_by_account_name(const std::string& account_name, std::string* email,
    std::string* error_message);

// Returns true when more than one email claims `account_name`.
// Contention clears automatically once the duplicate is repaired and upserted.
bool is_account_name_ambiguous(const std::string& account_name);

// Returns true when more than one account claims `character_name`.
// While true, find_owner_email_by_character() refuses so saves cannot land in the wrong account;
// unlinking the duplicate on disk and upserting clears contention without a reboot.
bool is_character_ambiguous(const std::string& character_name);

// Returns true when multiple record paths claim `email` with disagreeing account names.
// - Same-name flat/directory pairs are deduplicated by upsert() and are not ambiguous.
// - Clears when a rewrite makes claimed names agree or the record is quarantined, but not if one
//   file is deleted externally (requires reboot).
bool is_email_ambiguous(const std::string& email);

// Snapshot of one contested key for wizard diagnostics.
struct ContestedKey {
    // Key category: "character", "account name", or "email".
    std::string kind;
    // Normalized contested key value.
    std::string key;
    // Sorted claimants disputing the key (emails, or record paths when `kind` is "email").
    std::vector<std::string> claimants;
};

// Returns all contested keys sorted by `kind` then `key`.
std::vector<ContestedKey> contested_keys();

// Returns true when `email` is contested by multiple records (same predicate as
// is_email_ambiguous()). Lets callers tell a taken contested address apart from a free one.
bool is_contested_email(const std::string& email);

// Returns true when the normalized `email` is filed as quarantined.
bool is_quarantined(const std::string& email);

// Exact-key quarantine check without email normalization. Use for keys returned by
// account_index_quarantine_key(), which may be case-sensitive filesystem paths.
bool is_quarantined_record_key(const std::string& record_key);

// Returns all currently quarantined entries.
std::vector<Entry> quarantined_entries();
// Returns the number of currently quarantined entries.
std::size_t quarantined_count();

// Returns the number of indexed records (including quarantined entries).
std::size_t size();

// Clears all indexed entries and contention state and resets root_directory() to ".".
void clear();

// Sets the storage root directory that indexed record paths are relative to (default ".").
// Resolvers fall back to directory scans when their root does not match matches_root().
void set_root_directory(const std::string& root_directory);
// Returns the root directory currently associated with the index.
const std::string& root_directory();
// Returns true when `root_directory` equals the index's configured root directory.
bool matches_root(const std::string& root_directory);

// Enables or disables index lookups. Defaults to false for tests; enabled at boot on live servers.
void set_enabled(bool enabled);
// Returns true when account resolvers should consult this index.
bool is_enabled();

} // namespace account_index

#endif
