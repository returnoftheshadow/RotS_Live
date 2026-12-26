#ifndef ROTS_CHARACTER_REPOSITORY_CHARACTER_REPOSITORY_H
#define ROTS_CHARACTER_REPOSITORY_CHARACTER_REPOSITORY_H

#include "rots/character_repository/player_directory.h"
#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/initial_character_bundle.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/roster_order/roster_order.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/character_key.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/exploit_log_store.h"
#include "rots/storage_ports/store_result.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include "rots/storage_ports/vault_store.h"
#include "rots/world_catalog/prototype_catalog.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::character_repository {

// Everything a login needs, read together.
struct PlayerAggregate {
    persistence_dto::AccountRecord account; // The owning account.
    persistence_dto::CharacterRecord character; // The character as last saved.
    // Belongings as last saved, with old enchantments named as far as the catalog allows. Nothing
    // when none were ever saved.
    std::optional<persistence_dto::InventoryBundleRecord> inventory;
    // True when inventory came from an older save and was brought up to the current schema, its
    // enchantments named. The stored copy stays old until the next save.
    //
    // An older inventory keeps its schema when an object that looks enchanted has no prototype in
    // the catalog. Saved like that, it is examined again at the next login.
    bool inventory_upgraded = false;
};

// One line of an account's roster.
struct RosterEntry {
    std::string name; // Normalized roster name.
    std::int32_t level = 0; // Zero, like race, when the character cannot be read.
    std::int32_t race = 0; // RACE_* number.
    bool readable = false; // False when the saved character is missing or damaged.
};

// Loads and commits a player's account roster, character, belongings, vault and history as one
// unit, so that the stored records always agree.
//
// Every change is one batch, and published() tells whether it is stored.
//
// Changes need a current index and otherwise try nothing. They return INDEX_STALE before the first
// successful rebuild, after another repository changes a listed name, owner, ID or level, and after
// any failed rebuild: rebuild the index and retry. They return RECOVERY_REQUIRED after a commit
// that stopped halfway: inspect the store before rebuilding. All repositories for one backend must
// share a transaction coordinator.
//
// A key names the account by its normalized email and the character in any case. It is NOT_FOUND
// when that account does not list the character, whoever else may. Names are checked only for
// being storable; the caller applies the naming rules first. now is in Unix seconds. Other store
// failures are passed on.
//
// Calls sharing a store must be serialized by the caller.
class CharacterRepository {
public:
    // The records it works on, all of one backend. Each must outlive the repository.
    struct Stores {
        storage_ports::AccountStore& accounts; // Accounts with their rosters.
        storage_ports::CharacterStore& characters; // Characters and their belongings.
        storage_ports::VaultStore& vaults; // Bank vaults by account email.
        storage_ports::ExploitLogStore& exploits; // Characters' histories.
        storage_ports::TransactionCoordinator& transactions; // Opens batches for all of them.
    };

    // Constructs a repository backed by borrowed_stores, world_prototypes, and logger. All three
    // must outlive the repository; diagnostic logs never include player names.
    CharacterRepository(const Stores& borrowed_stores,
        const world_catalog::PrototypeCatalog& world_prototypes,
        diagnostic_log::DiagnosticLogger& logger)
        : stores(borrowed_stores)
        , prototypes(world_prototypes)
        , diagnostics(logger)
    {
    }

    CharacterRepository(const CharacterRepository&) = delete;
    CharacterRepository& operator=(const CharacterRepository&) = delete;
    CharacterRepository(CharacterRepository&&) = delete;
    CharacterRepository& operator=(CharacterRepository&&) = delete;

    // Reads every account and character and replaces the index. Fails on any unreadable record, a
    // name or ID used twice, and a character its own account does not list, leaving the index as it
    // was.
    [[nodiscard]] storage_ports::StoreStatus rebuild_index();
    // True when this snapshot can be used for changes.
    [[nodiscard]] bool index_current() const;
    // Returns the last local snapshot's entry for name in any case, or null. Check index_current
    // before relying on it. The entry stays valid until the next local change or rebuild.
    [[nodiscard]] const PlayerDirectory::Entry* find_player(std::string_view name) const;

    // Returns the account's characters as order_roster orders them, reading each one.
    [[nodiscard]] storage_ports::StoreResult<std::vector<RosterEntry>> roster(
        std::string_view owner_email, roster_order::RosterSort sort,
        roster_order::RosterFilter filter) const;
    // Loads the player's account, character, and optional inventory without modifying storage or
    // requiring a current index. Returns NOT_FOUND if the character was never saved.
    [[nodiscard]] storage_ports::StoreResult<PlayerAggregate> load_for_login(
        storage_ports::CharacterKey key) const;

    // Stores a new character and lists it last on the account. ALREADY_EXISTS when any account
    // lists the name, CONFLICT when its ID is in use, INVALID_ARGUMENT without an ID.
    [[nodiscard]] storage_ports::StoreStatus create_character(std::string_view owner_email,
        const persistence_dto::InitialCharacterBundle& bundle, std::int64_t now);
    // Stores the character, and its belongings unless inventory is null. INVALID_ARGUMENT when the
    // record has another name or no ID. CONFLICT when its ID is not the listed character's, as for
    // a save that comes after the character was replaced.
    [[nodiscard]] storage_ports::StoreStatus save(storage_ports::CharacterKey key,
        const persistence_dto::CharacterRecord& character,
        const persistence_dto::InventoryBundleRecord* inventory);
    // Adds events, newest first, to the character's history. INVALID_ARGUMENT when events is empty.
    [[nodiscard]] storage_ports::StoreStatus append_exploits(
        storage_ports::CharacterKey key, const std::vector<persistence_dto::ExploitEntry>& events);
    // Stores one of the account's vaults together with what save would store.
    [[nodiscard]] storage_ports::StoreStatus commit_bank_transaction(
        storage_ports::CharacterKey key, storage_ports::VaultStore::Side side,
        const persistence_dto::BankVaultRecord& vault,
        const persistence_dto::CharacterRecord& character,
        const persistence_dto::InventoryBundleRecord* inventory);
    // Records that the character entered the game: it becomes its account's last played one.
    [[nodiscard]] storage_ports::StoreStatus record_last_played(storage_ports::CharacterKey key);

    // Gives the character new_name, as spelled, and keeps its place on the roster and everything
    // saved for it, even files that cannot be read. ALREADY_EXISTS when any account lists the name,
    // this character included. NOT_FOUND also when the character was never saved.
    [[nodiscard]] storage_ports::StoreStatus rename_character(
        storage_ports::CharacterKey key, std::string_view new_name, std::int64_t now);
    // Removes the character from the store and the roster. One with no saved records, even one that
    // had some when it was indexed, is only taken off the roster. CONFLICT when the character is
    // missing but its belongings, history or a backup remain.
    [[nodiscard]] storage_ports::StoreStatus delete_character(storage_ports::CharacterKey key,
        storage_ports::CharacterStore::Removal removal, std::int64_t now);

private:
    using StageChange = std::function<storage_ports::StoreStatus(storage_ports::TransactionGuard&)>;
    using UpdateDirectory = std::function<bool()>;

    // Stages a change and commits it. Runs update_directory only once the change is published;
    // clears indexed_revision if update_directory returns false. An empty update_directory means
    // that the change leaves the index, here and elsewhere, as it was.
    [[nodiscard]] storage_ports::StoreStatus commit(
        const StageChange& stage, const UpdateDirectory& update_directory);
    // Returns the index update that saving character needs. It is empty when both the index and the
    // store already hold its ID and level. character must outlive the update.
    [[nodiscard]] storage_ports::StoreResult<UpdateDirectory> index_update(
        storage_ports::CharacterKey key, const persistence_dto::CharacterRecord& character);
    // Returns the account key names, if it lists the character.
    [[nodiscard]] storage_ports::StoreResult<persistence_dto::AccountRecord> load_owner(
        storage_ports::CharacterKey key) const;
    // Succeeds when key may be overwritten with character.
    [[nodiscard]] storage_ports::StoreStatus check_save(
        storage_ports::CharacterKey key, const persistence_dto::CharacterRecord& character) const;
    // Succeeds when the index is current and lists the character for key's account.
    [[nodiscard]] storage_ports::StoreStatus check_listed(storage_ports::CharacterKey key) const;
    // Stages the character and, unless null, its belongings.
    [[nodiscard]] storage_ports::StoreStatus stage_character(storage_ports::TransactionGuard& batch,
        std::string_view owner_email, const persistence_dto::CharacterRecord& character,
        const persistence_dto::InventoryBundleRecord* inventory);
    // Stages history as the character's first events, or nothing when it is empty.
    [[nodiscard]] storage_ports::StoreStatus stage_first_events(
        storage_ports::TransactionGuard& batch, storage_ports::CharacterKey key,
        const persistence_dto::ExploitHistory& history);

    Stores stores; // Borrowed record stores.
    const world_catalog::PrototypeCatalog& prototypes; // Tells which saved objects are weapons.
    diagnostic_log::DiagnosticLogger& diagnostics; // Receives failures an operator must see.
    PlayerDirectory directory; // Every listed character, as of the last published change.
    std::optional<std::uint64_t> indexed_revision; // Absent until the first successful rebuild.
};

} // namespace rots::character_repository

#endif
