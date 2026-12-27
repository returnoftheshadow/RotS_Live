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
// both copy the other files byte for byte. A file that already holds such an ID for the character, its
// owner or an object's loader is damaged and cannot be loaded. Nothing here checks that PlayerIdCounter gave an ID out.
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
    // server still keeps in an old record outside a folder; scan_accounts() reports those.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const override;
    // Stage the account under its normalized email. An email already held by another account
    // name is a CONFLICT, and so is a new gear path that would leave a character's gear behind at
    // the old one. A new account is a CONFLICT when its folder holds anything but the
    // account.json.tmp that a crash leaves. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::TransactionGuard& batch,
        const persistence_dto::AccountRecord& account) override;
    // Return every account at the exact path its record's email gives, or none before the first save.
    // Anything else that may hold an account is reported as a problem and left alone: a damaged or
    // misplaced record, an old one outside a folder of its own, a folder without a record, a linked
    // folder. Accounts that share an account name stay usable and are reported too.
    //
    // Hidden entries and unrelated files are passed over. So is a folder that is empty or holds only
    // account.json.tmp, which a crash leaves while an account is created, with a warning in the
    // store's log that does not name it.
    //
    // Fails when accounts/ or one of the game's letter folders in it is not a real folder or cannot
    // be listed. A missing one holds no accounts.
    [[nodiscard]] storage_ports::StoreResult<AccountScan> scan_accounts() const override;
    // Load a character. A file that holds another name is used under the one asked for, in lower case
    // with a capital first letter. IO_FAILURE when the file cannot be read. CORRUPT_DATA when it
    // cannot be decoded, has no ID, gives an own or owner's ID the server cannot hold, or something
    // other than a regular file stands there.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::CharacterRecord> load_character(
        storage_ports::CharacterKey key) const override;
    // Load committed equipment and follower inventory for a character. One that names a loader whose
    // ID the server cannot hold is CORRUPT_DATA.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::InventoryBundleRecord>
    load_inventory(storage_ports::CharacterKey key) const override;
    // Stage a character. Its ID must be nonzero and unchanged for an existing name.
    // A new name must have no leftover files or unfinished writes. Any failure aborts the batch.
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
    // the usual path is a CONFLICT until the character's next save, and so is an unfinished write
    // beside any of the files. Any failure aborts the batch.
    [[nodiscard]] storage_ports::StoreStatus rename_character(storage_ports::TransactionGuard& batch,
        storage_ports::CharacterKey key, const persistence_dto::CharacterRecord& renamed) override;
    // Verify and reserve the absence of all character assets, including migration backups. An
    // unfinished write of one is a CONFLICT too.
    [[nodiscard]] storage_ports::StoreStatus reserve_unsaved(
        storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key) override;
    // Stage removal of all saved character assets. Archives are create-only by player ID and key, and
    // can hold a character whose ID or owner's ID is too high to load. An unfinished write beside any
    // of the files is a CONFLICT.
    [[nodiscard]] storage_ports::StoreStatus delete_character(
        storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key,
        Removal removal) override;
    // Read every character that a usable account lists, without loading equipment. Each file is read
    // once, and those of unlisted characters not at all. Reported as problems and left alone: a
    // character file that is damaged or not listed, a character without its file whose gear, history
    // or backup remains, and an unfinished write beside a usable or unlisted character's file or a
    // vault. Damaged equipment is found only when it is loaded.
    [[nodiscard]] storage_ports::StoreResult<CharacterScan> scan_characters() const override;
    // RECOVERY_REQUIRED while an unfinished write lies beside the character, its history or its
    // equipment, and beside the account too when it names another equipment path, because that save
    // moves the file. One beside the backup or a vault does not count. CORRUPT_DATA when something
    // other than a regular file stands where the character or its equipment belongs, or the account
    // gives an equipment path that cannot be the character's. IO_FAILURE when a folder of theirs
    // cannot be listed. Otherwise fails as load_by_email does.
    [[nodiscard]] storage_ports::StoreStatus check_writable(
        storage_ports::CharacterKey key) const override;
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
