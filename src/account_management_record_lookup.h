#ifndef ACCOUNT_MANAGEMENT_RECORD_LOOKUP_H
#define ACCOUNT_MANAGEMENT_RECORD_LOOKUP_H

#include "account_management_types.h"

#include <string>

// Finds account records on disk by name, email or character, through account_index where it is
// authoritative. For the account sources; other callers use the reads in
// account_management_storage.h.
namespace account {

// Shared bucket-entry classification used by both for_each_account_record_on_disk (boot
// indexing) and account_storage_contains_unreadable_records (creation guard) so both agree on
// what counts as a record versus filesystem litter.
enum class BucketEntryKind {
    // Filesystem litter: skipped by boot enumeration and ignored by creation guards.
    NotARecord,
    // Directory layout: <bucket>/<email>/account.json.
    DirectoryRecord,
    // Legacy flat layout: <bucket>/<name>.json regular file.
    FlatRecord,
    // Candidate entry whose stat() failed with a non-ENOENT error (e.g., EACCES, EIO);
    // treated as an unreadable record rather than litter. ENOENT maps to NotARecord.
    Unreadable,
};

// How classify_bucket_entry judged one entry of a bucket directory.
struct BucketEntryClassification {
    BucketEntryKind kind = BucketEntryKind::NotARecord;
    // Record JSON path, or the failing stat() path for Unreadable entries.
    std::string record_path;
    // Set only for Unreadable.
    std::string failure_reason;
    // True when stat() confirmed a directory (and account.json wasn't ENOENT); false when the
    // entry itself could not be stat'ed so quarantine keys stay path-shaped.
    bool directory_layout = false;
};

// Judges the entry named entry_name in bucket_path. Dotfiles and a null name are not records.
BucketEntryClassification classify_bucket_entry(const std::string& bucket_path, const char* entry_name);

// Reads the account record at path into *account. Returns false if it cannot be read or parsed.
bool read_account_file_from_path(const std::string& path, AccountData* account, std::string* error_message);

// Resolves an email or account name to its normalized email storage key, or "" if
// unresolvable. Emails are validated and normalized without lookup; account names resolve via
// account_index when authoritative, else by reading the account file.
std::string resolve_account_storage_key(const std::string& root_directory, const std::string& account_identifier);

// Resolves account_name to its on-disk JSON path (preferring directory layout over legacy flat
// layout when both match the same account), using account_index when authoritative or scanning
// <root>/accounts/. Fails if multiple distinct accounts share account_name. The scan skips
// unreadable records, so a failure does not prove that the account is absent.
bool find_account_file_path_by_account_name(const std::string& root_directory, const std::string& account_name, std::string* account_path, std::string* error_message);

// Scans <root>/accounts/ to find the unique account owning character_name into
// *owner_account_name. Returns true with an empty output if unlinked (or if accounts/ is
// absent); returns false on unreadable records, I/O errors, or duplicate ownership claims.
bool find_character_owner_account(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message);

// Marks an indexed record as unreadable at runtime and logs once to log/mudlog (report-only;
// does not quarantine). Covers read failures that never reach the write chokepoint.
void note_unreadable_record_at_runtime(const std::string& record_key, const std::string& record_path, const std::string& reason);

// Loads the account matching email into *account, using account_index when authoritative (with
// single-stat adoption of post-boot restored records) or scanning <root>/accounts/ otherwise.
// Unreadable records are skipped deliberately so one corrupt file cannot block every email
// lookup (pinned by tests); creation fails closed via
// account_storage_contains_unreadable_records.
bool find_account_by_email_internal(const std::string& root_directory, const std::string& email, AccountData* account, std::string* error_message);

// Returns true if the bucket directory for email was quarantined as unreadable (individual
// emails inside an unreadable bucket were never enumerated).
bool email_bucket_is_quarantined(const std::string& root_directory, const std::string& email);

// Returns true when account_index is enabled and built against root_directory.
bool account_index_is_authoritative_for(const std::string& root_directory);

// Scans <root>/accounts/ and returns true (with error_message) if any non-quarantined bucket
// or account record cannot be read. Returns false if accounts/ is absent or all records are
// readable (or already quarantined at boot).
bool account_storage_contains_unreadable_records(const std::string& root_directory, std::string* error_message);

} // namespace account

#endif
