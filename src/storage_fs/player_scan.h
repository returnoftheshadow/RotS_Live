#ifndef ROTS_STORAGE_FS_PLAYER_SCAN_H
#define ROTS_STORAGE_FS_PLAYER_SCAN_H

#include "rots/persistence_dto/account_record.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/scan_problem.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rots::storage_fs::detail {

// Sorts everything under accounts/ into what the game can use and what is set aside as a problem.
// Each file is read at most once, and nothing is written. Use one object for one scan.
class PlayerScan {
public:
    // The borrowed store must outlive the scan.
    explicit PlayerScan(const AtomicFileStore& store)
        : files(store)
    {
    }

    // Return PlayerFiles::scan_accounts()'s result.
    [[nodiscard]] storage_ports::StoreResult<storage_ports::AccountStore::AccountScan> accounts();
    // Return PlayerFiles::scan_characters()'s result, reading each listed character through
    // characters.
    [[nodiscard]] storage_ports::StoreResult<storage_ports::CharacterStore::CharacterScan>
    characters(const storage_ports::CharacterStore& characters);

private:
    using Entries = std::vector<SurveyedEntry>;
    // Takes a usable account and everything its folder holds, sorted by key.
    using TakeAccount = std::function<void(persistence_dto::AccountRecord, const Entries&)>;

    // Give every usable account to take_account and fill the members below. Fails when the storage
    // does.
    [[nodiscard]] storage_ports::StoreStatus read_accounts(const TakeAccount& take_account);
    // Sort one entry of a letter folder, or of a folder that stands beside them.
    // group_email is the address that folder is named for, if any.
    void read_entry(const SurveyedEntry& entry, const std::string& group_email,
        const TakeAccount& take_account);
    // Report an account record outside a folder of its own.
    void read_old_record(const SurveyedEntry& entry, const std::string& group_email);
    // Read the account in a folder of its own.
    void read_account_folder(const SurveyedEntry& entry, const TakeAccount& take_account);
    // Return the account record at key, or nothing when it cannot be read or decoded.
    [[nodiscard]] std::optional<persistence_dto::AccountRecord> read_record(
        const std::filesystem::path& key) const;
    // Sort the character files of a usable account into in_out_scan. entries is what its folder
    // holds.
    void read_characters(const persistence_dto::AccountRecord& account, const Entries& entries,
        const storage_ports::CharacterStore& characters,
        storage_ports::CharacterStore::CharacterScan& in_out_scan);
    // Reserve the names that character files and unfinished writes in entries show in use, but for
    // the ones listed_by lists. It may be null.
    void reserve_names(const Entries& entries, const persistence_dto::AccountRecord* listed_by);
    // Report an entry that cannot be used.
    void report_unusable(const SurveyedEntry& entry);

    const AtomicFileStore& files; // Borrowed store that every read goes through.
    std::set<std::string> reserved_names; // Normalized names no new character may take.
    std::vector<storage_ports::ScanProblem> account_problems; // Every problem with an account.
    std::size_t empty_folders = 0; // Account folders passed over because they hold no account.
};

// True when an account's folder is empty, or holds only what a crash leaves while the account is
// created.
[[nodiscard]] bool holds_no_account(const std::vector<SurveyedEntry>& entries);

} // namespace rots::storage_fs::detail

#endif
