#pragma once
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/vault_store.h"

namespace rots::storage_fs {

// Scratch tree only. All adapters share the same coordinator and its exclusive-access
// contract. Serialize the full read, stage and commit sequence, including appends.
// The caller manages roster changes and unique character ownership in the same batch.
// Cancel delayed writes on deletion or verify the expected ID before staging by name.
class PlayerFiles final : public storage_ports::AccountStore, public storage_ports::CharacterStore, public storage_ports::VaultStore, public storage_ports::ExploitLogStore {
public:
    // The borrowed store must outlive all calls. Use it to open the write guard.
    explicit PlayerFiles(AtomicFileStore& store)
        : files(store)
    {
    }
    // Read the account at its canonical login key and verify the stored email.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::AccountRecord> load_by_email(std::string_view normalized_email) const override;
    // Stage the normalized account without following paths in roster links.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch, const persistence_dto::AccountRecord& account) override;
    // Validate the complete account index and reject duplicate names.
    [[nodiscard]] storage_ports::StoreResult<std::vector<persistence_dto::AccountRecord>> list_all() const override;
    // Check the recorded name against the requested owner-relative key.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(storage_ports::CharacterKey key) const override;
    // Decode saved equipment and companions.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::InventoryBundleRecord> load_inventory(storage_ports::CharacterKey key) const override;
    // Stage a nonzero identity. New names must have no remaining assets.
    [[nodiscard]] storage_ports::StoreStatus save_character(storage_ports::TransactionGuard& batch, std::string_view owner_email, const persistence_dto::CharacterRecord& character) override;
    // Stage equipment for a committed character or one saved earlier in this batch.
    [[nodiscard]] storage_ports::StoreStatus save_inventory(storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key, const persistence_dto::InventoryBundleRecord& inventory) override;
    // Remove all saved character assets. Archives are create-only by player ID and key.
    [[nodiscard]] storage_ports::StoreStatus delete_character(storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key, Removal removal) override;
    // Read and validate every character identity without loading equipment.
    [[nodiscard]] storage_ports::StoreResult<std::vector<Summary>> scan_summaries() const override;
    // Load one account-name partition. Email keys are invalid.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::BankVaultRecord> load_vault(std::string_view normalized_account_name, Side side) const override;
    // Stage one partition by account name independently of email changes.
    [[nodiscard]] storage_ports::StoreStatus save_vault(storage_ports::TransactionGuard& batch, std::string_view normalized_account_name, Side side, const persistence_dto::BankVaultRecord& vault) override;
    // Read an existing newest-first history.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::ExploitHistory> load_history(storage_ports::CharacterKey key) const override;
    // Prepend to a committed character or one saved earlier in this batch.
    // An absent history starts empty.
    [[nodiscard]] storage_ports::StoreStatus append(storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key, const std::vector<persistence_dto::ExploitEntry>& events) override;

private:
    AtomicFileStore& files; // One transaction domain across all player aggregates.
};
} // namespace rots::storage_fs
