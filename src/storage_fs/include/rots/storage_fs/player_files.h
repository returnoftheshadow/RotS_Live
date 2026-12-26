#ifndef ROTS_STORAGE_FS_PLAYER_FILES_H
#define ROTS_STORAGE_FS_PLAYER_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/vault_store.h"

namespace rots::storage_fs {

// Stores accounts, characters, vaults and exploit logs in one AtomicFileStore.
// Use only on a scratch tree under that store's exclusive access. Serialize each full read,
// stage and commit sequence, appends included. Stage roster changes and character ownership
// in the same batch. Cancel delayed writes when a character is deleted, or check the
// expected ID before staging by name.
class PlayerFiles final : public storage_ports::AccountStore,
                          public storage_ports::CharacterStore,
                          public storage_ports::VaultStore,
                          public storage_ports::ExploitLogStore {
public:
    // The borrowed store must outlive all calls. Use it to open the write guard.
    explicit PlayerFiles(AtomicFileStore& store)
        : files(store)
    {
    }
    // Read the account at its canonical login key and verify the stored email.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const override;
    // Stage the account under its normalized email. An email already held by another account
    // name is a CONFLICT. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch,
        const persistence_dto::AccountRecord& account) override;
    // Return every account, or none before the first save. A completely empty account folder is no
    // account and is skipped with a warning in the store's log, which does not name it. One that
    // holds anything without an account record is CORRUPT_DATA. See AccountStore::list_all() for
    // read-failure semantics; a repeated account name is a CONFLICT.
    [[nodiscard]] storage_ports::StoreResult<std::vector<persistence_dto::AccountRecord>>
    list_all() const override;
    // Load a character. A record with another name or no ID is CORRUPT_DATA.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(
        storage_ports::CharacterKey key) const override;
    // Load committed equipment and follower inventory for a character.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::InventoryBundleRecord>
    load_inventory(storage_ports::CharacterKey key) const override;
    // Stage a character. Its ID must be nonzero and unchanged for an existing name. That ID
    // and the player ID in character.owner must fit the legacy range or be issued already.
    // A new name must have no leftover files. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save_character(storage_ports::TransactionGuard& batch,
        std::string_view owner_email, const persistence_dto::CharacterRecord& character) override;
    // Stage equipment for a committed character or one saved earlier in this batch.
    [[nodiscard]] storage_ports::StoreStatus save_inventory(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key,
        const persistence_dto::InventoryBundleRecord& inventory) override;
    // Stage the character under renamed.name and the removal of its old files. The other files are
    // moved byte for byte, so fields and formats this store does not know survive. Any failure
    // aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus rename_character(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key, const persistence_dto::CharacterRecord& renamed) override;
    // Verify and reserve the absence of all character assets, including migration backups.
    [[nodiscard]] storage_ports::StoreStatus reserve_unsaved(
        storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key) override;
    // Stage removal of all saved character assets. Archives are create-only by player ID and key.
    [[nodiscard]] storage_ports::StoreStatus delete_character(
        storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key,
        Removal removal) override;
    // Read and validate every character identity without loading equipment.
    [[nodiscard]] storage_ports::StoreResult<std::vector<Summary>> scan_summaries() const override;
    // Load one account-name partition. Email keys are invalid.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_account_name, Side side) const override;
    // Stage one partition by account name independently of email changes.
    [[nodiscard]] storage_ports::StoreStatus save_vault(storage_ports::TransactionGuard& batch,
        std::string_view normalized_account_name, Side side,
        const persistence_dto::BankVaultRecord& vault) override;
    // Read an existing exploit history in ExploitLogStore::load_history() order.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::ExploitHistory> load_history(
        storage_ports::CharacterKey key) const override;
    // Prepend to a committed character or one saved earlier in this batch.
    // An absent history starts empty. An empty list of events is rejected.
    [[nodiscard]] storage_ports::StoreStatus append(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key,
        const std::vector<persistence_dto::ExploitEntry>& events) override;

private:
    AtomicFileStore& files; // Borrowed store that every read and staged write goes through.
};

} // namespace rots::storage_fs

#endif
