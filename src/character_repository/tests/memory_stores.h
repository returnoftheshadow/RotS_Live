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
    std::map<std::string, persistence_dto::AccountRecord, std::less<>> accounts; // By email.
    std::map<std::string, persistence_dto::CharacterRecord> characters;
    std::map<std::string, persistence_dto::InventoryBundleRecord> inventories;
    std::map<std::string, persistence_dto::ExploitHistory> histories;
    std::map<std::string, persistence_dto::BankVaultRecord> vaults; // By "account name/side".
    std::vector<std::string> archived; // Keys of deleted characters that were kept.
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
        return load(records.accounts, std::string(normalized_email));
    }

    StoreStatus save(TransactionGuard&, const persistence_dto::AccountRecord& account) override
    {
        return stage([&]() -> void { staged.accounts[account.normalized_email] = account; });
    }

    storage_ports::StoreResult<std::vector<persistence_dto::AccountRecord>>
    list_all() const override
    {
        using Accounts = storage_ports::StoreResult<std::vector<persistence_dto::AccountRecord>>;
        if (next_call_fails()) {
            return Accounts::failure(StoreError::IO_FAILURE);
        }

        std::vector<persistence_dto::AccountRecord> accounts;
        for (const std::pair<const std::string, persistence_dto::AccountRecord>& entry : records.accounts) {
            accounts.push_back(entry.second);
        }
        return Accounts::success(std::move(accounts));
    }

    storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(
        CharacterKey key) const override
    {
        if (character_loads_fail) {
            return storage_ports::StoreResult<persistence_dto::CharacterRecord>::failure(
                StoreError::IO_FAILURE);
        }
        return load(records.characters, path(key));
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
        return stage([&]() -> void { staged.characters[name] = character; });
    }

    StoreStatus save_inventory(TransactionGuard&, CharacterKey key,
        const persistence_dto::InventoryBundleRecord& inventory) override
    {
        if (staged.characters.count(path(key)) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }
        return stage([&]() -> void { staged.inventories[path(key)] = inventory; });
    }

    StoreStatus reserve_unsaved(TransactionGuard& batch, CharacterKey key) override
    {
        const std::string name = path(key);
        if (reserved_names.count(name) || staged.characters.count(name)
            || staged.inventories.count(name) || staged.histories.count(name)) {
            batch.abort();
            return StoreStatus::failure(StoreError::CONFLICT);
        }
        return stage([&]() -> void { reserved_names.insert(name); });
    }

    StoreStatus delete_character(TransactionGuard&, CharacterKey key, Removal removal) override
    {
        if (staged.characters.count(path(key)) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }
        return stage([&]() -> void {
            staged.characters.erase(path(key));
            staged.inventories.erase(path(key));
            staged.histories.erase(path(key));
            if (removal == Removal::ARCHIVE) {
                staged.archived.push_back(path(key));
            }
        });
    }

    storage_ports::StoreResult<std::vector<Summary>> scan_summaries() const override
    {
        using Summaries = storage_ports::StoreResult<std::vector<Summary>>;
        if (next_call_fails()) {
            return Summaries::failure(StoreError::IO_FAILURE);
        }

        std::vector<Summary> summaries;
        for (const std::pair<const std::string, persistence_dto::CharacterRecord>& entry : records.characters) {
            const persistence_dto::CharacterRecord& character = entry.second;
            const std::string owner_email = entry.first.substr(0, entry.first.find('/'));
            summaries.push_back(
                { character.persistent_id, character.name, character.level, owner_email });
        }
        return Summaries::success(std::move(summaries));
    }

    storage_ports::StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_account_name, Side side) const override
    {
        return load(records.vaults, path(normalized_account_name, side));
    }

    StoreStatus save_vault(TransactionGuard&, std::string_view normalized_account_name, Side side,
        const persistence_dto::BankVaultRecord& vault) override
    {
        return stage([&]() -> void { staged.vaults[path(normalized_account_name, side)] = vault; });
    }

    storage_ports::StoreResult<persistence_dto::ExploitHistory> load_history(
        CharacterKey key) const override
    {
        return load(records.histories, path(key));
    }

    StoreStatus append(TransactionGuard&, CharacterKey key,
        const std::vector<persistence_dto::ExploitEntry>& events) override
    {
        if (events.empty()) {
            return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
        }

        if (staged.characters.count(path(key)) == 0) {
            return StoreStatus::failure(StoreError::NOT_FOUND);
        }
        return stage([&]() -> void {
            std::vector<persistence_dto::ExploitEntry>& entries = staged.histories[path(key)].entries;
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

    bool next_call_fails() const { return ++calls == failing_call; }

    template <class Table>
    storage_ports::StoreResult<typename Table::mapped_type> load(
        const Table& table, const std::string& key) const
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
