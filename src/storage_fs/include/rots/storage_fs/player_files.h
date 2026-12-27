#ifndef ROTS_STORAGE_FS_PLAYER_FILES_H
#define ROTS_STORAGE_FS_PLAYER_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/vault_store.h"

namespace rots::storage_fs {

// Stores accounts, characters, vaults and exploit logs in one AtomicFileStore, in the folders the
// game uses. A character's gear is read where its account's link says, which can be a subfolder, or at
// the usual path when nothing is there. An account that cannot be read fails every call about gear.
// Open the store with KeyRules::GAME_FOLDERS, or a character called "aux" is refused.
// Use only on a scratch tree under that store's exclusive access. Serialize each full read,
// stage and commit sequence, appends included. Stage roster changes and character ownership
// in the same batch. Cancel delayed writes when a character is deleted, or check the
// expected ID before staging by name.
// Saving a record that holds a player ID above 2147483647, the highest the server can hold, is a
// CONFLICT that aborts the batch. That covers a character, its owner, whoever loaded an object and an
// exploit's victim. Renaming checks only the character's own record, and archiving checks nothing:
// both copy the other files byte for byte. Nothing here checks that PlayerIdCounter gave an ID out.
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
    // Read the account at its canonical login key and verify the stored email. NOT_FOUND for one the
    // server still keeps in an old record outside a folder; list_all() reports those.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const override;
    // Stage the account under its normalized email. An email already held by another account
    // name is a CONFLICT, and so is a new gear path that would leave a character's gear behind at
    // the old one. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch,
        const persistence_dto::AccountRecord& account) override;
    // Return every account, or none before the first save. A completely empty account folder is no
    // account and is skipped with a warning in the store's log, which does not name it. One that
    // holds anything without an account record is CORRUPT_DATA, and so is an account in the wrong
    // letter folder or an old record outside a folder of its own. See AccountStore::list_all() for
    // read-failure semantics; a repeated account name is a CONFLICT.
    [[nodiscard]] storage_ports::StoreResult<std::vector<persistence_dto::AccountRecord>>
    list_all() const override;
    // Load a character. A record with another name or no ID is CORRUPT_DATA.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(
        storage_ports::CharacterKey key) const override;
    // Load committed equipment and follower inventory for a character.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::InventoryBundleRecord>
    load_inventory(storage_ports::CharacterKey key) const override;
    // Stage a character. Its ID must be nonzero and unchanged for an existing name.
    // A new name must have no leftover files. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save_character(storage_ports::TransactionGuard& batch,
        std::string_view owner_email, const persistence_dto::CharacterRecord& character) override;
    // Stage equipment for a committed character or one saved earlier in this batch. It goes to the
    // usual path. When the account names another, the account is staged with the usual one and the
    // file there is removed. Such a batch cannot also save that account, or move the gear of
    // another of its characters.
    [[nodiscard]] storage_ports::StoreStatus save_inventory(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key,
        const persistence_dto::InventoryBundleRecord& inventory) override;
    // Stage the character under renamed.name and the removal of its old files. The other files are
    // moved byte for byte, so fields and formats this store does not know survive. Gear moves to its
    // usual path, so save the account with that link in the same batch. Gear at both the linked and
    // the usual path is a CONFLICT until the character's next save. Any failure aborts the batch.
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
    // Load one side's vault from the account's folder.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_email, Side side) const override;
    // Stage one side's vault in the account's folder.
    [[nodiscard]] storage_ports::StoreStatus save_vault(storage_ports::TransactionGuard& batch,
        std::string_view normalized_email, Side side,
        const persistence_dto::BankVaultRecord& vault) override;
    // Read an existing exploit history in ExploitLogStore::load_history() order.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::ExploitHistory> load_history(
        storage_ports::CharacterKey key) const override;
    // Prepend to a committed character or one saved earlier in this batch.
    // An absent history starts empty. An empty list of events is rejected.
    // Victims already in the history are checked too.
    [[nodiscard]] storage_ports::StoreStatus append(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key,
        const std::vector<persistence_dto::ExploitEntry>& events) override;

private:
    // Stage the end of a gear path the account named: the usual link, then its file's removal.
    [[nodiscard]] storage_ports::StoreStatus retire_gear_path(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key, const std::filesystem::path& old_path);

    AtomicFileStore& files; // Borrowed store that every read and staged write goes through.
};

} // namespace rots::storage_fs

#endif
