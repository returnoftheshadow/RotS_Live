#include "account_management_record_lookup.h"

#include "account_index.h"
#include "account_management_error_message.h"
#include "account_management_filesystem.h"
#include "account_management_identity.h"
#include "account_management_storage.h"
#include "account_management_stored_paths.h"
#include "utils.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace account {

namespace {
    bool read_account_file_from_bucket_entry(const std::string& bucket_path, const dirent& account_entry, AccountData* account, std::string* error_message)
    {
        const BucketEntryClassification classification = classify_bucket_entry(bucket_path, account_entry.d_name);
        switch (classification.kind) {
        case BucketEntryKind::NotARecord:
            // Sentinel message checked by callers to skip non-record litter without failing scans.
            set_error(error_message, "Entry is not an account record.");
            return false;
        case BucketEntryKind::Unreadable:
            set_error(error_message, classification.failure_reason);
            return false;
        case BucketEntryKind::DirectoryRecord:
        case BucketEntryKind::FlatRecord:
            break;
        }

        return read_account_file_from_path(classification.record_path, account, error_message);
    }

    bool is_directory_bucket_entry(const std::string& bucket_path, const dirent& account_entry)
    {
        // Delegate to classify_bucket_entry so directory-layout detection stays consistent.
        return classify_bucket_entry(bucket_path, account_entry.d_name).directory_layout;
    }

    // Derives the quarantine key for an unparsed bucket entry via account_index_quarantine_key
    // using the shared BucketEntryClassification so keys match for_each_account_record_on_disk.
    std::string account_index_key_for_unparsed_bucket_entry(const std::string& entry_name,
        const BucketEntryClassification& classification)
    {
        AccountRecordOnDisk record;
        record.directory_entry_name = entry_name;
        record.record_path = classification.record_path;
        record.directory_layout = classification.directory_layout;
        record.parsed = false;
        return account_index_quarantine_key(record);
    }

    // Derives the path-shaped quarantine key for an unreadable bucket via
    // account_index_quarantine_key.
    std::string account_index_key_for_unreadable_bucket(const std::string& bucket_path)
    {
        AccountRecordOnDisk record;
        record.record_path = bucket_path;
        record.directory_layout = false;
        record.parsed = false;
        return account_index_quarantine_key(record);
    }
} // namespace

BucketEntryClassification classify_bucket_entry(const std::string& bucket_path, const char* entry_name)
{
    BucketEntryClassification classification;

    // Skip all dotfiles (".", "..", swap files, AppleDouble "._*" files) as litter.
    if (entry_name == nullptr || entry_name[0] == '.')
        return classification;

    const std::string entry_path = bucket_path + "/" + entry_name;
    struct stat entry_info { };
    if (stat(entry_path.c_str(), &entry_info) != 0) {
        // ENOENT (e.g., dangling symlink) is litter.
        if (errno == ENOENT)
            return classification;

        classification.kind = BucketEntryKind::Unreadable;
        classification.record_path = entry_path;
        classification.failure_reason = "Failed to stat account record '" + entry_path + "': " + std::strerror(errno);
        return classification;
    }

    if (S_ISDIR(entry_info.st_mode)) {
        classification.directory_layout = true;
        const std::string account_json_path = entry_path + "/account.json";
        struct stat account_json_info { };
        if (stat(account_json_path.c_str(), &account_json_info) != 0) {
            // Directory without account.json is transient litter (e.g., interrupted write).
            if (errno == ENOENT) {
                classification.directory_layout = false;
                return classification;
            }

            // Non-ENOENT stat failure (e.g., EACCES on directory): mark unreadable while
            // keeping directory_layout true so the email directory name stays quarantined.
            classification.kind = BucketEntryKind::Unreadable;
            classification.record_path = account_json_path;
            classification.failure_reason = "Failed to stat account file '" + account_json_path + "': " + std::strerror(errno);
            return classification;
        }

        classification.kind = BucketEntryKind::DirectoryRecord;
        classification.record_path = account_json_path;
        return classification;
    }

    // Require a regular file so FIFOs or device nodes named "*.json" are ignored as litter.
    if (!S_ISREG(entry_info.st_mode))
        return classification;

    const std::string file_name = entry_name;
    if (!(file_name.length() >= 6 && file_name.compare(file_name.length() - 5, 5, ".json") == 0))
        return classification;

    classification.kind = BucketEntryKind::FlatRecord;
    classification.record_path = entry_path;
    return classification;
}

bool read_account_file_from_path(const std::string& path, AccountData* account, std::string* error_message)
{
    FILE* file = std::fopen(path.c_str(), "r");
    if (file == nullptr) {
        set_error(error_message, "Failed to open account file '" + path + "': " + std::strerror(errno));
        return false;
    }

    std::string json;
    char buffer[1024];
    while (true) {
        const size_t bytes_read = std::fread(buffer, sizeof(char), sizeof(buffer), file);
        if (bytes_read > 0)
            json.append(buffer, bytes_read);

        if (bytes_read < sizeof(buffer)) {
            if (std::ferror(file)) {
                std::fclose(file);
                set_error(error_message, "Failed to read account file '" + path + "'.");
                return false;
            }
            break;
        }
    }

    std::fclose(file);
    return deserialize_account_from_json(json, account, error_message);
}

std::string resolve_account_storage_key(const std::string& root_directory, const std::string& account_identifier)
{
    if (account_identifier.find('@') != std::string::npos) {
        if (!is_valid_email(account_identifier, nullptr))
            return "";
        return normalize_email(account_identifier);
    }

    if (!validate_identifier_for_path(account_identifier, "Account name", nullptr))
        return "";

    // Use the authoritative index directly rather than parsing the record path (a legacy flat
    // record's parent directory is the bucket name, not the email).
    if (account_index::is_enabled() && account_index::matches_root(root_directory)) {
        std::string storage_key;
        if (!account_index::find_email_by_account_name(account_identifier, &storage_key, nullptr))
            return "";
        return storage_key;
    }

    AccountData stored_account;
    if (read_account_file(root_directory, account_identifier, &stored_account, nullptr))
        return normalize_email(stored_account.normalized_email);

    return "";
}

// Bug: the fallback scan's outer accounts/ loop skips only "." and ".." instead of all
// dotfiles (d_name[0] == '.'), unlike for_each_account_record_on_disk.
bool find_account_file_path_by_account_name(const std::string& root_directory, const std::string& account_name, std::string* account_path, std::string* error_message)
{
    if (account_path == nullptr) {
        set_error(error_message, "Account-path output parameter must not be null.");
        return false;
    }

    // Index fast path for authoritative roots; non-authoritative roots fall through to scan.
    if (account_index::is_enabled() && account_index::matches_root(root_directory)) {
        std::string indexed_path;
        if (!account_index::find_path_by_account_name(account_name, &indexed_path, error_message))
            return false;

        *account_path = indexed_path;
        set_error(error_message, "");
        return true;
    }

    const std::string normalized_account_name = normalize_account_name(account_name);
    const std::string accounts_directory = root_directory + "/accounts";
    DIR* accounts_dir = opendir(accounts_directory.c_str());
    if (accounts_dir == nullptr) {
        set_error(error_message, "Failed to open account file for account '" + normalized_account_name + "': " + std::strerror(errno));
        return false;
    }

    bool found_match = false;
    bool matched_is_directory = false;
    std::string matched_path;
    while (dirent* bucket_entry = readdir(accounts_dir)) {
        if (std::strcmp(bucket_entry->d_name, ".") == 0 || std::strcmp(bucket_entry->d_name, "..") == 0)
            continue;

        const std::string bucket_path = accounts_directory + "/" + bucket_entry->d_name;
        struct stat bucket_info { };
        if (stat(bucket_path.c_str(), &bucket_info) != 0 || !S_ISDIR(bucket_info.st_mode))
            continue;

        DIR* bucket_dir = opendir(bucket_path.c_str());
        if (bucket_dir == nullptr) {
            closedir(accounts_dir);
            set_error(error_message, "Failed to open account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            return false;
        }

        while (dirent* account_entry = readdir(bucket_dir)) {
            if (std::strcmp(account_entry->d_name, ".") == 0 || std::strcmp(account_entry->d_name, "..") == 0)
                continue;

            AccountData stored_account;
            std::string read_error;
            if (!read_account_file_from_bucket_entry(bucket_path, *account_entry, &stored_account, &read_error))
                continue;

            if (stored_account.account_name != normalized_account_name)
                continue;

            const std::string entry_path = bucket_path + "/" + account_entry->d_name;
            const bool candidate_is_directory = is_directory_bucket_entry(bucket_path, *account_entry);
            const std::string candidate_path = candidate_is_directory ? (entry_path + "/account.json") : entry_path;
            if (found_match) {
                AccountData matched_account;
                std::string matched_read_error;
                if (!read_account_file_from_path(matched_path, &matched_account, &matched_read_error)) {
                    closedir(bucket_dir);
                    closedir(accounts_dir);
                    set_error(error_message, matched_read_error);
                    return false;
                }

                if (matched_account.account_name == stored_account.account_name && matched_account.normalized_email == stored_account.normalized_email) {
                    if (candidate_is_directory && !matched_is_directory) {
                        matched_path = candidate_path;
                        matched_is_directory = true;
                    }
                    continue;
                }

                closedir(bucket_dir);
                closedir(accounts_dir);
                set_error(error_message, "Multiple account records exist for account '" + normalized_account_name + "'.");
                return false;
            }

            matched_path = candidate_path;
            found_match = true;
            matched_is_directory = candidate_is_directory;
        }

        closedir(bucket_dir);
    }

    closedir(accounts_dir);
    if (!found_match) {
        set_error(error_message, "Failed to open account file for account '" + normalized_account_name + "': " + std::strerror(ENOENT));
        return false;
    }

    *account_path = matched_path;
    set_error(error_message, "");
    return true;
}

// Bug: the outer accounts/ loop skips only "." and ".." instead of all dotfiles
// (d_name[0] == '.'), unlike for_each_account_record_on_disk.
bool find_character_owner_account(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message)
{
    if (owner_account_name == nullptr) {
        set_error(error_message, "Owner-account output parameter must not be null.");
        return false;
    }

    owner_account_name->clear();

    const std::string accounts_directory = root_directory + "/accounts";
    DIR* accounts_dir = opendir(accounts_directory.c_str());
    if (accounts_dir == nullptr) {
        if (errno == ENOENT) {
            set_error(error_message, "");
            return true;
        }

        set_error(error_message, "Failed to open accounts directory '" + accounts_directory + "': " + std::strerror(errno));
        return false;
    }

    bool found_match = false;
    while (dirent* bucket_entry = readdir(accounts_dir)) {
        if (std::strcmp(bucket_entry->d_name, ".") == 0 || std::strcmp(bucket_entry->d_name, "..") == 0)
            continue;

        const std::string bucket_path = accounts_directory + "/" + bucket_entry->d_name;
        struct stat bucket_info { };
        if (stat(bucket_path.c_str(), &bucket_info) != 0 || !S_ISDIR(bucket_info.st_mode))
            continue;

        DIR* bucket_dir = opendir(bucket_path.c_str());
        if (bucket_dir == nullptr) {
            closedir(accounts_dir);
            set_error(error_message, "Failed to open account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            return false;
        }

        while (dirent* account_entry = readdir(bucket_dir)) {
            if (std::strcmp(account_entry->d_name, ".") == 0 || std::strcmp(account_entry->d_name, "..") == 0)
                continue;

            AccountData stored_account;
            std::string read_error;
            if (!read_account_file_from_bucket_entry(bucket_path, *account_entry, &stored_account, &read_error)) {
                if (read_error == "Entry is not an account record.")
                    continue;
                closedir(bucket_dir);
                closedir(accounts_dir);
                set_error(error_message, read_error);
                return false;
            }

            if (account_has_character(stored_account, character_name)) {
                if (found_match) {
                    closedir(bucket_dir);
                    closedir(accounts_dir);
                    set_error(error_message, "Multiple account records claim that linked character.");
                    return false;
                }

                *owner_account_name = stored_account.account_name;
                found_match = true;
            }
        }

        closedir(bucket_dir);
    }

    closedir(accounts_dir);
    set_error(error_message, "");
    return true;
}

void note_unreadable_record_at_runtime(const std::string& record_key, const std::string& record_path, const std::string& reason)
{
    if (record_key.empty())
        return;
    if (!account_index::note_unreadable_at_runtime(record_key, reason.empty() ? "Account record could not be read." : reason))
        return;

    char log_buffer[MAX_STRING_LENGTH];
    std::snprintf(log_buffer, sizeof(log_buffer),
        "Account record '%s' could not be read after boot: %s (the account is still indexed; `account index` lists it)",
        record_path.c_str(), reason.empty() ? "Account record could not be read." : reason.c_str());
    log(log_buffer);
    mudlog(log_buffer, BRF, LEVEL_IMMORT, TRUE);
}

// Bug: the fallback scan's outer accounts/ loop skips only "." and ".." instead of all
// dotfiles.
bool find_account_by_email_internal(const std::string& root_directory, const std::string& email, AccountData* account, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    // Index fast path for authoritative roots. The unknown-email text must stay identical to
    // the fallback scan's: interpre.cpp compares against it to offer account creation.
    if (account_index::is_enabled() && account_index::matches_root(root_directory)) {
        std::string indexed_path;
        if (!account_index::find_path_by_email(email, &indexed_path, error_message)) {
            // On an index miss for a non-quarantined, non-contested email, probe the
            // deterministic path once to adopt a record restored on disk after boot.
            const std::string normalized_email_key = normalize_email(email);
            if (account_index::is_quarantined(normalized_email_key)
                || account_index::is_contested_email(normalized_email_key)) {
                // Already answered by the index; do not adopt.
                return false;
            }

            const std::string appeared_path = account_file_path_from_email(root_directory, normalized_email_key);
            AccountData appeared_account;
            std::string appeared_error;
            if (!path_exists(appeared_path)
                || !read_account_file_from_path(appeared_path, &appeared_account, &appeared_error)
                || normalize_email(appeared_account.normalized_email) != normalized_email_key)
                return false;

            // Adopt the restored record into the index so all resolvers see it.
            account_index::upsert(appeared_account, appeared_path);
            *account = appeared_account;
            set_error(error_message, "");
            return true;
        }
        std::string read_error;
        if (read_account_file_from_path(indexed_path, account, &read_error)) {
            set_error(error_message, "");
            return true;
        }
        note_unreadable_record_at_runtime(normalize_email(email), indexed_path, read_error);
        set_error(error_message, read_error);
        return false;
    }

    const std::string normalized_email = normalize_email(email);
    const std::string accounts_directory = root_directory + "/accounts";
    DIR* accounts_dir = opendir(accounts_directory.c_str());
    if (accounts_dir == nullptr) {
        if (errno == ENOENT) {
            set_error(error_message, "No account exists for that email address.");
            return false;
        }

        set_error(error_message, "Failed to open accounts directory '" + accounts_directory + "': " + std::strerror(errno));
        return false;
    }

    bool found_match = false;
    bool matched_is_directory = false;
    AccountData matched_account;
    while (dirent* bucket_entry = readdir(accounts_dir)) {
        if (std::strcmp(bucket_entry->d_name, ".") == 0 || std::strcmp(bucket_entry->d_name, "..") == 0)
            continue;

        const std::string bucket_path = accounts_directory + "/" + bucket_entry->d_name;
        struct stat bucket_info { };
        if (stat(bucket_path.c_str(), &bucket_info) != 0 || !S_ISDIR(bucket_info.st_mode))
            continue;

        DIR* bucket_dir = opendir(bucket_path.c_str());
        if (bucket_dir == nullptr) {
            closedir(accounts_dir);
            set_error(error_message, "Failed to open account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            return false;
        }

        while (dirent* account_entry = readdir(bucket_dir)) {
            if (std::strcmp(account_entry->d_name, ".") == 0 || std::strcmp(account_entry->d_name, "..") == 0)
                continue;

            AccountData stored_account;
            std::string read_error;
            if (!read_account_file_from_bucket_entry(bucket_path, *account_entry, &stored_account, &read_error)) {
                // Redundant sentinel check: both branches skip. Skipping unreadable records
                // here is intended (see the header).
                if (read_error == "Entry is not an account record.")
                    continue;
                continue;
            }

            if (stored_account.normalized_email == normalized_email) {
                if (found_match) {
                    if (matched_account.account_name == stored_account.account_name && matched_account.normalized_email == stored_account.normalized_email) {
                        const bool candidate_is_directory = is_directory_bucket_entry(bucket_path, *account_entry);
                        if (candidate_is_directory && !matched_is_directory) {
                            matched_account = stored_account;
                            matched_is_directory = true;
                        }
                        continue;
                    }

                    closedir(bucket_dir);
                    closedir(accounts_dir);
                    set_error(error_message, "Multiple account records exist for that email address.");
                    return false;
                }

                matched_account = stored_account;
                found_match = true;
                matched_is_directory = is_directory_bucket_entry(bucket_path, *account_entry);
            }
        }

        closedir(bucket_dir);
    }

    closedir(accounts_dir);
    if (found_match) {
        *account = matched_account;
        set_error(error_message, "");
        return true;
    }

    set_error(error_message, "No account exists for that email address.");
    return false;
}

bool email_bucket_is_quarantined(const std::string& root_directory, const std::string& email)
{
    const std::string bucket_path = root_directory + "/accounts/" + account_bucket_for_name(normalize_email(email));
    return account_index::is_quarantined_record_key(account_index_key_for_unreadable_bucket(bucket_path));
}

bool account_index_is_authoritative_for(const std::string& root_directory)
{
    return account_index::is_enabled() && account_index::matches_root(root_directory);
}

bool account_storage_contains_unreadable_records(const std::string& root_directory, std::string* error_message)
{
    const std::string accounts_directory = root_directory + "/accounts";
    DIR* accounts_dir = opendir(accounts_directory.c_str());
    if (accounts_dir == nullptr) {
        if (errno == ENOENT) {
            set_error(error_message, "");
            return false;
        }

        set_error(error_message, "Failed to open accounts directory '" + accounts_directory + "': " + std::strerror(errno));
        return true;
    }

    while (dirent* bucket_entry = readdir(accounts_dir)) {
        // Skip all dotfiles (matches for_each_account_record_on_disk).
        if (bucket_entry->d_name[0] == '.')
            continue;

        const std::string bucket_path = accounts_directory + "/" + bucket_entry->d_name;
        struct stat bucket_info { };
        if (stat(bucket_path.c_str(), &bucket_info) != 0 || !S_ISDIR(bucket_info.st_mode))
            continue;

        DIR* bucket_dir = opendir(bucket_path.c_str());
        if (bucket_dir == nullptr) {
            // Skip buckets already quarantined at boot (not gated on index authority because
            // an unreadable bucket disables lookups while keeping its quarantine active).
            if (account_index::is_quarantined_record_key(account_index_key_for_unreadable_bucket(bucket_path)))
                continue;

            closedir(accounts_dir);
            set_error(error_message, "Failed to open account bucket directory '" + bucket_path + "': " + std::strerror(errno));
            return true;
        }

        while (dirent* account_entry = readdir(bucket_dir)) {
            const BucketEntryClassification classification = classify_bucket_entry(bucket_path, account_entry->d_name);
            if (classification.kind == BucketEntryKind::NotARecord)
                continue;

            if (classification.kind != BucketEntryKind::Unreadable) {
                AccountData stored_account;
                if (read_account_file_from_path(classification.record_path, &stored_account, nullptr))
                    continue;
            }

            // Skip records already quarantined at boot (their addresses remain reserved).
            if (account_index::is_quarantined_record_key(
                    account_index_key_for_unparsed_bucket_entry(account_entry->d_name, classification)))
                continue;

            closedir(bucket_dir);
            closedir(accounts_dir);
            set_error(error_message, "Existing account records could not be read safely.");
            return true;
        }

        closedir(bucket_dir);
    }

    closedir(accounts_dir);
    set_error(error_message, "");
    return false;
}

} // namespace account
