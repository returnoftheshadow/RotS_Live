#ifndef ROTS_CHARACTER_REPOSITORY_TESTS_MEMORY_STORES_H
#define ROTS_CHARACTER_REPOSITORY_TESTS_MEMORY_STORES_H

#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/vault_store.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::character_repository::testing_support {

// Everything the stores hold. Characters, inventories and histories are keyed "email/name".
struct Records {
    std::map<std::string, persistence_dto::AccountRecord, std::less<>> accounts; // Committed accounts by normalized email.
    std::map<std::string, persistence_dto::CharacterRecord, std::less<>> characters; // Saved character records by "email/name".
    std::map<std::string, persistence_dto::InventoryBundleRecord, std::less<>> inventories; // Saved inventory bundles by "email/name".
    std::map<std::string, persistence_dto::ExploitHistory, std::less<>> histories; // Exploit histories by "email/name".
    std::map<std::string, persistence_dto::BankVaultRecord, std::less<>> vaults; // Bank vaults by "email/side".
    std::vector<std::string> archived; // Keys of deleted characters that were kept.
    // Why the record of a saved character cannot be used, by "email/name". Scans leave it out, and
    // neither a load nor a save of it succeeds. It can be erased when it is only undecodable.
    std::map<std::string, storage_ports::StoreError, std::less<>> damaged;
};

// Returns the fields the repository decides, one record a line, to compare stores whole.
inline std::string to_text(const Records& records)
{
    std::ostringstream text;
    for (const auto& [email, account] : records.accounts) {
        text << "account " << email << " updated=" << account.updated_at
             << " last=" << account.last_played_character << " roster=";
        for (const std::string& name : account.characters) {
            text << name << ",";
        }
        text << " links=";
        for (const persistence_dto::AccountRecord::Link& link : account.character_links) {
            text << link.character_name << ":" << link.character_path << ":" << link.object_path
                 << ":" << link.exploits_path << ",";
        }
        text << "\n";
    }

    for (const auto& [key, character] : records.characters) {
        text << "character " << key << " name=" << character.name
             << " id=" << character.persistent_id.value() << " level=" << character.level << "\n";
    }

    for (const auto& [key, inventory] : records.inventories) {
        text << "inventory " << key << " gold=" << inventory.gold << "\n";
    }

    for (const auto& [key, history] : records.histories) {
        text << "history " << key << " events=";
        for (const persistence_dto::ExploitEntry& entry : history.entries) {
            text << entry.victim_name << ",";
        }
        text << "\n";
    }

    for (const auto& [key, vault] : records.vaults) {
        text << "vault " << key << " coins=" << vault.coins << "\n";
    }

    for (const std::string& key : records.archived) {
        text << "archived " << key << "\n";
    }

    for (const auto& [key, reason] : records.damaged) {
        text << "damaged " << key << " reason=" << static_cast<int>(reason) << "\n";
    }
    return text.str();
}

// Keeps records in memory and publishes a batch only when it commits. Any one call can be made to
// fail. Follows the rules of the real store that the repository relies on.
class MemoryStores final : public storage_ports::AccountStore,
                           public storage_ports::CharacterStore,
                           public storage_ports::VaultStore,
                           public storage_ports::ExploitLogStore,
                           public storage_ports::TransactionCoordinator {
    using StoreError = storage_ports::StoreError;
    using StoreStatus = storage_ports::StoreStatus;
    using CharacterKey = storage_ports::CharacterKey;
    using TransactionGuard = storage_ports::TransactionGuard;

public:
    storage_ports::StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const override
    {
        return load(records.accounts, normalized_email);
    }

    StoreStatus save(TransactionGuard&, const persistence_dto::AccountRecord& account) override
    {
        return stage([&]() -> void { staged.accounts[account.normalized_email] = account; });
    }

    storage_ports::StoreResult<AccountScan> scan_accounts() const override
    {
        using Accounts = storage_ports::StoreResult<AccountScan>;
        if (next_call_fails()) {
            return Accounts::failure(StoreError::IO_FAILURE);
        }

        std::vector<persistence_dto::AccountRecord> accounts;
        accounts.reserve(records.accounts.size());
        for (const std::pair<const std::string, persistence_dto::AccountRecord>& entry : records.accounts) {
            accounts.push_back(entry.second);
        }
        return Accounts::success({ std::move(accounts), account_problems });
    }

    storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(
        CharacterKey key) const override
    {
        if (character_loads_fail) {
            return storage_ports::StoreResult<persistence_dto::CharacterRecord>::failure(
                StoreError::IO_FAILURE);
        }

        const std::string key_path = path(key);
        const auto damage = records.damaged.find(key_path);
        if (damage != records.damaged.end()) {
            return storage_ports::StoreResult<persistence_dto::CharacterRecord>::failure(
                damage->second);
        }
        return load(records.characters, key_path);
    }

    storage_ports::StoreResult<persistence_dto::InventoryBundleRecord> load_inventory(
        CharacterKey key) const override
    {
        return load(records.inventories, path(key));
    }

    StoreStatus save_character(TransactionGuard& batch, std::string_view owner_email,
        const persistence_dto::CharacterRecord& character) override
    {
        const std::string name = path({ owner_email, character.name });
        if (reserved_names.count(name)) {
            batch.abort();
            return StoreStatus::failure(StoreError::CONFLICT);
        }

        const auto damage = staged.damaged.find(name);
        if (damage != staged.damaged.end()) {
            batch.abort();
            return StoreStatus::failure(damage->second);
        }
        return stage([&]() -> void { staged.characters[name] = character; });
    }

    StoreStatus save_inventory(TransactionGuard&, CharacterKey key,
        const persistence_dto::InventoryBundleRecord& inventory) override
    {
        const std::string key_path = path(key);
        if (staged.characters.count(key_path) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }
        return stage([&]() -> void { staged.inventories[key_path] = inventory; });
    }

    StoreStatus rename_character(TransactionGuard& batch, CharacterKey key,
        const persistence_dto::CharacterRecord& renamed) override
    {
        const std::string old_path = path(key);
        const std::string new_path = path({ key.owner_email, renamed.name });
        if (staged.characters.count(old_path) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }

        if (staged.characters.count(new_path) > 0 || staged.inventories.count(new_path) > 0
            || staged.histories.count(new_path) > 0) {
            batch.abort();
            return StoreStatus::failure(StoreError::CONFLICT);
        }
        return stage([&]() -> void {
            staged.characters.erase(old_path);
            staged.characters[new_path] = renamed;
            move_record(staged.inventories, old_path, new_path);
            move_record(staged.histories, old_path, new_path);
        });
    }

    StoreStatus reserve_unsaved(TransactionGuard& batch, CharacterKey key) override
    {
        const std::string name = path(key);
        const bool is_reserved = reserved_names.count(name) > 0;
        const bool has_character = staged.characters.count(name) > 0;
        const bool has_inventory = staged.inventories.count(name) > 0;
        const bool has_history = staged.histories.count(name) > 0;
        if (is_reserved || has_character || has_inventory || has_history) {
            batch.abort();
            return StoreStatus::failure(StoreError::CONFLICT);
        }
        return stage([&]() -> void { reserved_names.insert(name); });
    }

    StoreStatus delete_character(TransactionGuard&, CharacterKey key, Removal removal) override
    {
        const std::string key_path = path(key);
        if (staged.characters.count(key_path) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }

        const auto damage = staged.damaged.find(key_path);
        const bool undecodable
            = damage != staged.damaged.end() && damage->second == StoreError::CORRUPT_DATA;
        if (damage != staged.damaged.end() && (!undecodable || removal == Removal::ARCHIVE)) {
            return StoreStatus::failure(damage->second);
        }
        return stage([&]() -> void {
            staged.damaged.erase(key_path);
            staged.characters.erase(key_path);
            staged.inventories.erase(key_path);
            staged.histories.erase(key_path);
            if (removal == Removal::ARCHIVE) {
                staged.archived.push_back(key_path);
            }
        });
    }

    StoreStatus check_writable(CharacterKey key) const override
    {
        const auto reason = unwritable.find(path(key));
        if (reason != unwritable.end()) {
            return StoreStatus::failure(reason->second);
        }
        return StoreStatus::success({ });
    }

    storage_ports::StoreResult<CharacterScan> scan_characters() const override
    {
        using Summaries = storage_ports::StoreResult<CharacterScan>;
        if (next_call_fails()) {
            return Summaries::failure(StoreError::IO_FAILURE);
        }

        std::vector<Summary> summaries;
        summaries.reserve(records.characters.size());
        for (const std::pair<const std::string, persistence_dto::CharacterRecord>& entry : records.characters) {
            if (records.damaged.count(entry.first) > 0) {
                continue;
            }

            const persistence_dto::CharacterRecord& character = entry.second;
            const std::size_t slash = entry.first.find('/');
            const std::string owner_email = entry.first.substr(0, slash);
            summaries.push_back(
                { character.persistent_id, character.name, character.level, owner_email });
        }
        return Summaries::success({ std::move(summaries), taken_names, character_problems });
    }

    storage_ports::StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_email, Side side) const override
    {
        const std::string vault_path = path(normalized_email, side);
        return load(records.vaults, vault_path);
    }

    StoreStatus save_vault(TransactionGuard&, std::string_view normalized_email, Side side,
        const persistence_dto::BankVaultRecord& vault) override
    {
        const std::string vault_path = path(normalized_email, side);
        return stage([&]() -> void { staged.vaults[vault_path] = vault; });
    }

    storage_ports::StoreResult<persistence_dto::ExploitHistory> load_history(
        CharacterKey key) const override
    {
        const std::string key_path = path(key);
        return load(records.histories, key_path);
    }

    StoreStatus append(TransactionGuard&, CharacterKey key,
        const std::vector<persistence_dto::ExploitEntry>& events) override
    {
        if (events.empty()) {
            return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
        }

        const std::string key_path = path(key);
        if (staged.characters.count(key_path) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }
        return stage([&]() -> void {
            std::vector<persistence_dto::ExploitEntry>& entries = staged.histories[key_path].entries;
            entries.insert(entries.begin(), events.begin(), events.end());
        });
    }

    storage_ports::StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
    {
        using Opened = storage_ports::StoreResult<std::unique_ptr<TransactionGuard>>;
        if (next_call_fails()) {
            return Opened::failure(StoreError::IO_FAILURE);
        }
        ++batches;
        reserved_names.clear();
        staged = records;
        return Opened::success(std::make_unique<Batch>(*this));
    }

    Records records; // What is stored.
    // What check_writable reports for a character, by "email/name". Nothing else looks at it.
    std::map<std::string, StoreError, std::less<>> unwritable;
    std::vector<storage_ports::ScanProblem> account_problems; // What every scan of accounts reports.
    std::vector<storage_ports::ScanProblem> character_problems; // The same for characters.
    std::vector<std::string> taken_names; // Names every scan of characters reserves.
    int failing_call = 0; // Counts from 1 the call that fails with IO_FAILURE; 0 for none.
    bool character_loads_fail = false; // Every load_character fails with IO_FAILURE while set.
    std::optional<StoreError> commit_failure; // What every commit reports instead of success.
    mutable int calls = 0; // Calls made so far.
    int batches = 0; // Batches opened so far.

private:
    // The one open batch of its stores.
    class Batch final : public TransactionGuard {
    public:
        explicit Batch(MemoryStores& owner)
            : stores(owner)
        {
        }

        void abort() noexcept override { aborted = true; }

        StoreStatus commit() override
        {
            if (aborted) {
                return StoreStatus::failure(StoreError::ABORTED);
            }

            if (stores.next_call_fails()) {
                return StoreStatus::failure(StoreError::IO_FAILURE);
            }

            const std::optional<StoreError>& failure = stores.commit_failure;
            if (!failure || *failure == StoreError::COMMITTED_CLEANUP_FAILED) {
                stores.records = stores.staged;
            }

            if (failure) {
                return StoreStatus::failure(*failure);
            }
            return StoreStatus::success({ });
        }

    private:
        bool aborted = false; // No staged changes may be published after a conflict.
        MemoryStores& stores; // Holds the staged and stored records.
    };

    static std::string path(CharacterKey key)
    {
        std::string file = std::string(key.owner_email) + "/";
        for (const char letter : key.name) {
            if (letter >= 'A' && letter <= 'Z') {
                file += static_cast<char>(letter - 'A' + 'a');
            } else {
                file += letter;
            }
        }
        return file;
    }

    static std::string path(std::string_view account_name, Side side)
    {
        return std::string(account_name) + "/" + std::to_string(static_cast<int>(side));
    }

    // Files the record at old_path under new_path, if there is one.
    template <class Table>
    static void move_record(
        Table& in_out_table, const std::string& old_path, const std::string& new_path)
    {
        typename Table::node_type record = in_out_table.extract(old_path);
        if (!record.empty()) {
            record.key() = new_path;
            in_out_table.insert(std::move(record));
        }
    }

    bool next_call_fails() const { return ++calls == failing_call; }

    template <class Table>
    storage_ports::StoreResult<typename Table::mapped_type> load(
        const Table& table, std::string_view key) const
    {
        using Loaded = storage_ports::StoreResult<typename Table::mapped_type>;
        if (next_call_fails()) {
            return Loaded::failure(StoreError::IO_FAILURE);
        }

        const auto found = table.find(key);
        if (found == table.end()) {
            return Loaded::failure(StoreError::NOT_FOUND);
        }
        return Loaded::success(found->second);
    }

    template <class Change>
    StoreStatus stage(Change change)
    {
        if (next_call_fails()) {
            return StoreStatus::failure(StoreError::IO_FAILURE);
        }
        change();
        return StoreStatus::success({ });
    }

    std::set<std::string> reserved_names; // Roster-only names claimed by this batch.
    Records staged; // The records as the open batch would leave them.
};

} // namespace rots::character_repository::testing_support

#endif
