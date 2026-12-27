#include "rots/character_repository/character_repository.h"

#include "rots/bit_flags/bit_flags.h"
#include "rots/old_enchantments/old_enchantments.h"
#include "rots/storage_keys/identity.h"

#include <algorithm>
#include <map>
#include <utility>

namespace rots::character_repository {
using diagnostic_log::Severity;
using old_enchantments::PrototypeLookup;
using old_enchantments::PrototypeTraits;
using old_enchantments::SavedObjectTraits;
using persistence_dto::AccountRecord;
using persistence_dto::BankVaultRecord;
using persistence_dto::CharacterRecord;
using persistence_dto::ExploitEntry;
using persistence_dto::ExploitHistory;
using persistence_dto::InventoryBundleRecord;
using persistence_dto::ObjectRecord;
using roster_order::RosterFilter;
using roster_order::RosterRow;
using roster_order::RosterSort;
using storage_keys::normalize;
using storage_ports::AccountStore;
using storage_ports::CharacterKey;
using storage_ports::CharacterStore;
using storage_ports::ScanProblem;
using storage_ports::StoreError;
using storage_ports::StoreResult;
using storage_ports::StoreStatus;
using storage_ports::TransactionGuard;
using storage_ports::VaultStore;

namespace {

    // Inventory schemas before and since saves name an object's enchantments.
    constexpr std::uint32_t UNRECORDED_ENCHANTMENTS_SCHEMA = 1;
    constexpr std::uint32_t RECORDED_ENCHANTMENTS_SCHEMA = 2;

    StoreStatus done()
    {
        return StoreStatus::success({ });
    }

    // True when result says that nothing is stored, rather than that reading failed.
    template <class Record>
    bool absent(const StoreResult<Record>& result)
    {
        return !result && *result.error() == StoreError::NOT_FOUND;
    }

    bool lists(const AccountRecord& account, std::string_view character_name)
    {
        return std::find(account.characters.begin(), account.characters.end(), character_name)
            != account.characters.end();
    }

    bool last_played(const AccountRecord& account, std::string_view character_name)
    {
        return normalize(account.last_played_character) == character_name;
    }

    // Points a roster link at the files of character_name.
    void set_link(AccountRecord::Link& out_link, const std::string& character_name)
    {
        out_link.character_name = character_name;
        out_link.character_path = character_name + ".character.json";
        out_link.object_path = character_name + ".objects.json";
        out_link.exploits_path = character_name + ".exploits.json";
    }

    void add_to_roster(AccountRecord& in_out_account, const std::string& character_name)
    {
        in_out_account.characters.push_back(character_name);
        AccountRecord::Link& link = in_out_account.character_links.emplace_back();
        set_link(link, character_name);
    }

    void rename_on_roster(AccountRecord& in_out_account, const std::string& character_name,
        const std::string& new_name)
    {
        std::replace(in_out_account.characters.begin(), in_out_account.characters.end(),
            character_name, new_name);
        for (AccountRecord::Link& link : in_out_account.character_links) {
            if (link.character_name == character_name) {
                set_link(link, new_name);
            }
        }

        if (last_played(in_out_account, character_name)) {
            in_out_account.last_played_character = new_name;
        }
    }

    void remove_from_roster(AccountRecord& in_out_account, const std::string& character_name)
    {
        std::vector<std::string>& characters = in_out_account.characters;
        const auto removed_names = std::remove(characters.begin(), characters.end(), character_name);
        characters.erase(removed_names, characters.end());
        std::vector<AccountRecord::Link>& links = in_out_account.character_links;
        const auto removed_links = std::remove_if(links.begin(), links.end(),
            [&character_name](const AccountRecord::Link& link) -> bool {
                return link.character_name == character_name;
            });
        links.erase(removed_links, links.end());

        if (last_played(in_out_account, character_name)) {
            in_out_account.last_played_character.clear();
        }
    }

    // Records the enchantment of every object that carries one its save does not name.
    void record_old_enchantments(
        std::vector<ObjectRecord>& in_out_objects, const PrototypeLookup& find_prototype)
    {
        for (ObjectRecord& object : in_out_objects) {
            SavedObjectTraits traits;
            traits.item_number = object.prototype.value();
            traits.extra_flags = object.extra_flags;
            traits.recorded_enchantments = object.enchants.size();
            const std::size_t slots = std::min(object.affects.size(), traits.affects.size());
            for (std::size_t slot = 0; slot < slots; ++slot) {
                traits.affects[slot]
                    = { object.affects[slot].location, object.affects[slot].modifier };
            }

            const std::optional<ObjectRecord::Enchantment> enchantment
                = old_enchantments::find_old_enchantment(traits, find_prototype);
            if (enchantment) {
                object.enchants.push_back(*enchantment);
            }
        }
    }

    // Names the old enchantments on the belongings of a character and its followers. Returns
    // whether that brought older belongings to the current schema. They keep the old one when an
    // object that looks enchanted has no prototype, so that a later load can still name its
    // enchantment.
    bool upgrade(InventoryBundleRecord& in_out_inventory,
        const world_catalog::PrototypeCatalog& prototypes,
        diagnostic_log::DiagnosticLogger& diagnostics)
    {
        if (in_out_inventory.schema_version != UNRECORDED_ENCHANTMENTS_SCHEMA) {
            return false;
        }

        bool prototype_missing = false;
        // Asked only about objects that look enchanted.
        const PrototypeLookup find_prototype
            = [&prototypes, &prototype_missing](
                  std::int32_t item_number) -> std::optional<PrototypeTraits> {
            const persistence_dto::WorldObjDef* const prototype
                = prototypes.find_object(domain_ids::ObjVnum { item_number });
            if (prototype == nullptr) {
                prototype_missing = true;
                return std::nullopt;
            }
            return PrototypeTraits { prototype->type,
                static_cast<bit_flags::BitFlags>(prototype->flags) };
        };
        record_old_enchantments(in_out_inventory.objects, find_prototype);
        for (InventoryBundleRecord::Follower& follower : in_out_inventory.followers) {
            record_old_enchantments(follower.objects, find_prototype);
        }

        if (prototype_missing) {
            diagnostics.log(Severity::WARNING,
                "old inventory not upgraded, an object that looks enchanted has no prototype");
            return false;
        }
        in_out_inventory.schema_version = RECORDED_ENCHANTMENTS_SCHEMA;
        return true;
    }

    // Adds one problem of this kind for each sharer. accounts must hold their owners.
    void add_shared(ScanProblem::Kind kind, const std::vector<PlayerDirectory::Entry>& sharers,
        const std::vector<AccountRecord>& accounts, std::vector<ScanProblem>& in_out_problems)
    {
        if (sharers.empty()) {
            return;
        }

        std::map<std::string_view, std::string_view> account_names; // By normalized email.
        for (const AccountRecord& account : accounts) {
            account_names.emplace(account.normalized_email, account.account_name);
        }

        for (const PlayerDirectory::Entry& sharer : sharers) {
            ScanProblem problem;
            problem.kind = kind;
            problem.folder_email = sharer.owner_email;
            problem.record_email = sharer.owner_email;
            problem.account_name = account_names[sharer.owner_email];
            problem.character = sharer.name;
            in_out_problems.push_back(std::move(problem));
        }
    }

    // Returns the roster row of a saved character, without its name.
    RosterRow make_row(const CharacterRecord& character)
    {
        RosterRow row;
        row.level = character.level;
        row.race = character.race;
        row.readable = true;
        // Saved professions start at mage, number 1.
        const std::size_t professions
            = std::min(character.professions.size(), row.points.size() - 1);
        for (std::size_t index = 0; index < professions; ++index) {
            const CharacterRecord::Profession& profession = character.professions[index];
            // A save may hold the points in either field. The server takes coeff first.
            std::int32_t points = profession.points;
            if (profession.coeff != 0) {
                points = profession.coeff;
            }
            row.points[index + 1] = points;
        }
        return row;
    }

} // namespace

StoreStatus CharacterRepository::rebuild_index()
{
    const StoreResult<AccountStore::AccountScan> accounts = stores.accounts.scan_accounts();
    if (!accounts) {
        stores.transactions.invalidate_character_indexes();
        diagnostics.log(Severity::ERROR, "character index not rebuilt, accounts unreadable");
        return StoreStatus::failure(*accounts.error());
    }

    const StoreResult<CharacterStore::CharacterScan> saved_characters
        = stores.characters.scan_characters();
    if (!saved_characters) {
        stores.transactions.invalidate_character_indexes();
        diagnostics.log(Severity::ERROR, "character index not rebuilt, characters unreadable");
        return StoreStatus::failure(*saved_characters.error());
    }

    const StoreStatus rebuilt = directory.rebuild(accounts.value()->accounts,
        saved_characters.value()->characters, saved_characters.value()->taken_names);
    if (!rebuilt) {
        stores.transactions.invalidate_character_indexes();
        diagnostics.log(
            Severity::ERROR, "character index not rebuilt, rosters and characters disagree");
        return rebuilt;
    }

    std::vector<ScanProblem> problems_found = accounts.value()->problems;
    const std::vector<ScanProblem>& character_problems = saved_characters.value()->problems;
    problems_found.insert(
        problems_found.end(), character_problems.begin(), character_problems.end());
    add_shared(ScanProblem::Kind::SHARED_CHARACTER_NAME, directory.sharing_a_name(),
        accounts.value()->accounts, problems_found);
    add_shared(ScanProblem::Kind::SHARED_PLAYER_ID, directory.sharing_an_id(),
        accounts.value()->accounts, problems_found);
    found_problems = std::move(problems_found);
    if (!found_problems.empty()) {
        diagnostics.log(Severity::WARNING,
            "character index rebuilt, saved records with problems: "
                + std::to_string(found_problems.size()));
    }

    index_built = true;
    indexed_revision = stores.transactions.character_revision();
    return done();
}

bool CharacterRepository::index_current() const
{
    const StoreStatus current = stores.transactions.check_character_index(indexed_revision);
    return static_cast<bool>(current);
}

const std::vector<storage_ports::ScanProblem>& CharacterRepository::problems() const
{
    return found_problems;
}

bool CharacterRepository::name_taken(std::string_view name) const
{
    return directory.name_taken(name);
}

const PlayerDirectory::Entry* CharacterRepository::find_player(std::string_view name) const
{
    return directory.find(name);
}

StoreResult<std::vector<RosterEntry>> CharacterRepository::roster(
    std::string_view owner_email, RosterSort sort, RosterFilter filter) const
{
    using Roster = StoreResult<std::vector<RosterEntry>>;
    const StoreResult<AccountRecord> account = stores.accounts.load_by_email(owner_email);
    if (!account) {
        return Roster::failure(*account.error());
    }

    const std::vector<std::string>& names = account.value()->characters;
    std::vector<RosterRow> rows;
    rows.reserve(names.size());
    for (const std::string& name : names) {
        const StoreResult<CharacterRecord> character = stores.characters.load_character({ owner_email, name });
        RosterRow row;
        if (character) {
            row = make_row(*character.value());
        }
        row.name = name;
        rows.push_back(row);
    }

    const std::vector<std::size_t> order = roster_order::order_roster(rows, sort, filter);
    std::vector<RosterEntry> entries;
    entries.reserve(order.size());
    for (const std::size_t position : order) {
        const RosterRow& row = rows[position];
        entries.push_back({ std::string(row.name), row.level, row.race, row.readable });
    }
    return Roster::success(std::move(entries));
}

StoreResult<PlayerAggregate> CharacterRepository::load_for_login(CharacterKey key) const
{
    using Login = StoreResult<PlayerAggregate>;
    if (!index_built) {
        return Login::failure(StoreError::INDEX_STALE);
    }

    const StoreResult<AccountRecord> account = load_owner(key);
    if (!account) {
        return Login::failure(*account.error());
    }

    // A save would refuse each of these, so the player must not enter the game.
    if (directory.shared(key.name)) {
        return Login::failure(StoreError::CONFLICT);
    }

    if (!directory.listed_by(key.name, key.owner_email)) {
        return Login::failure(StoreError::INDEX_STALE);
    }

    const StoreStatus writable = stores.characters.check_writable(key);
    if (!writable) {
        return Login::failure(*writable.error());
    }

    const StoreResult<CharacterRecord> character = stores.characters.load_character(key);
    if (!character) {
        return Login::failure(*character.error());
    }

    const StoreResult<InventoryBundleRecord> inventory = stores.characters.load_inventory(key);
    if (!inventory && !absent(inventory)) {
        return Login::failure(*inventory.error());
    }

    const StoreStatus same_character = check_loaded_id(key, character.value()->persistent_id);
    if (!same_character) {
        return Login::failure(*same_character.error());
    }

    PlayerAggregate player { *account.value(), *character.value(), std::nullopt, false };
    if (inventory) {
        player.inventory = *inventory.value();
        player.inventory_upgraded = upgrade(*player.inventory, prototypes, diagnostics);
    }
    return Login::success(std::move(player));
}

StoreStatus CharacterRepository::create_character(std::string_view owner_email,
    const persistence_dto::InitialCharacterBundle& bundle, std::int64_t now)
{
    const StoreStatus current = stores.transactions.check_character_index(indexed_revision);
    if (!current) {
        return current;
    }

    const CharacterRecord& character = bundle.character;
    const bool valid_name = storage_keys::valid_character_name(character.name);
    if (!valid_name || character.persistent_id.value() == 0) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    if (directory.name_taken(character.name)) {
        return StoreStatus::failure(StoreError::ALREADY_EXISTS);
    }

    if (directory.used_by_another(character.persistent_id, character.name)) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }

    const StoreResult<AccountRecord> loaded = stores.accounts.load_by_email(owner_email);
    if (!loaded) {
        return StoreStatus::failure(*loaded.error());
    }

    AccountRecord account = *loaded.value();
    const std::string normalized_name = normalize(character.name);
    add_to_roster(account, normalized_name);
    account.updated_at = now;

    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        StoreStatus staged = stage_character(batch, owner_email, character, &bundle.inventory);
        if (staged) {
            staged = stage_first_events(batch, { owner_email, character.name }, bundle.exploits);
        }

        if (!staged) {
            return staged;
        }
        return stores.accounts.save(batch, account);
    };
    return commit(stage, [&]() -> bool {
        directory.add(
            { character.name, std::string(owner_email), character.persistent_id, character.level });
        return true;
    });
}

StoreStatus CharacterRepository::save(
    CharacterKey key, const CharacterRecord& character, const InventoryBundleRecord* inventory)
{
    const StoreStatus allowed = check_save(key, character);
    if (!allowed) {
        return allowed;
    }

    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        return stage_character(batch, key.owner_email, character, inventory);
    };
    const StoreResult<UpdateDirectory> update_directory = index_update(key, character);
    if (!update_directory) {
        return StoreStatus::failure(*update_directory.error());
    }
    return commit(stage, *update_directory.value());
}

StoreStatus CharacterRepository::append_exploits(
    CharacterKey key, const std::vector<ExploitEntry>& events)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        return stores.exploits.append(batch, key, events);
    };
    return commit(stage, nullptr);
}

StoreStatus CharacterRepository::commit_bank_transaction(CharacterKey key, VaultStore::Side side,
    const BankVaultRecord& vault, const CharacterRecord& character,
    const InventoryBundleRecord* inventory)
{
    const StoreStatus allowed = check_save(key, character);
    if (!allowed) {
        return allowed;
    }

    const StoreResult<AccountRecord> account = load_owner(key);
    if (!account) {
        return StoreStatus::failure(*account.error());
    }

    const std::string& email = account.value()->normalized_email;
    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        const StoreStatus staged = stores.vaults.save_vault(batch, email, side, vault);
        if (!staged) {
            return staged;
        }
        return stage_character(batch, key.owner_email, character, inventory);
    };
    const StoreResult<UpdateDirectory> update_directory = index_update(key, character);
    if (!update_directory) {
        return StoreStatus::failure(*update_directory.error());
    }
    return commit(stage, *update_directory.value());
}

StoreStatus CharacterRepository::record_last_played(CharacterKey key)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const StoreResult<AccountRecord> loaded = load_owner(key);
    if (!loaded) {
        return StoreStatus::failure(*loaded.error());
    }

    const std::string character_name = normalize(key.name);
    if (last_played(*loaded.value(), character_name)) {
        return done();
    }

    AccountRecord account = *loaded.value();
    account.last_played_character = character_name;
    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        return stores.accounts.save(batch, account);
    };
    return commit(stage, nullptr);
}

StoreStatus CharacterRepository::rename_character(
    CharacterKey key, std::string_view new_name, std::int64_t now)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    if (!storage_keys::valid_character_name(new_name)) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    if (directory.name_taken(new_name)) {
        return StoreStatus::failure(StoreError::ALREADY_EXISTS);
    }

    const StoreResult<AccountRecord> owner = load_owner(key);
    if (!owner) {
        return StoreStatus::failure(*owner.error());
    }

    const StoreResult<CharacterRecord> saved = stores.characters.load_character(key);
    if (!saved) {
        return StoreStatus::failure(*saved.error());
    }

    AccountRecord account = *owner.value();
    const std::string old_normalized = normalize(key.name);
    const std::string new_normalized = normalize(new_name);
    rename_on_roster(account, old_normalized, new_normalized);
    account.updated_at = now;
    CharacterRecord character = *saved.value();
    character.name = new_name;

    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        const StoreStatus moved = stores.characters.rename_character(batch, key, character);
        if (!moved) {
            return moved;
        }
        return stores.accounts.save(batch, account);
    };
    const domain_ids::PersistentId persistent_id = character.persistent_id;
    return commit(stage, [this, key, new_name, persistent_id]() -> bool {
        const bool renamed = directory.rename(key.name, new_name);
        if (!renamed) {
            const std::uint64_t id_value = persistent_id.value();
            const std::string id_text = std::to_string(id_value);
            diagnostics.log(Severity::ERROR,
                "character directory failed to rename committed character (id " + id_text
                    + "); marking index stale");
        }

        return renamed;
    });
}

StoreStatus CharacterRepository::delete_character(
    CharacterKey key, CharacterStore::Removal removal, std::int64_t now)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const StoreResult<AccountRecord> owner = load_owner(key);
    if (!owner) {
        return StoreStatus::failure(*owner.error());
    }

    // Asked of the store, because files can disappear after they were indexed. A damaged character
    // is still there to delete.
    const StoreResult<CharacterRecord> saved = stores.characters.load_character(key);
    const bool unsaved = absent(saved);
    if (!saved && !unsaved && *saved.error() != StoreError::CORRUPT_DATA) {
        return StoreStatus::failure(*saved.error());
    }

    AccountRecord account = *owner.value();
    const std::string normalized_name = normalize(key.name);
    remove_from_roster(account, normalized_name);
    account.updated_at = now;

    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        StoreStatus staged = done();
        if (unsaved) {
            staged = stores.characters.reserve_unsaved(batch, key);
        } else {
            staged = stores.characters.delete_character(batch, key, removal);
        }

        if (!staged) {
            return staged;
        }
        return stores.accounts.save(batch, account);
    };
    return commit(stage, [this, key]() -> bool {
        const bool removed = directory.remove(key.name);
        if (!removed) {
            diagnostics.log(Severity::ERROR,
                "character directory failed to remove deleted character; marking index stale");
        }

        return removed;
    });
}

StoreStatus CharacterRepository::commit(
    const StageChange& stage, const UpdateDirectory& update_directory)
{
    const StoreResult<std::unique_ptr<TransactionGuard>> opened = stores.transactions.begin_write();
    if (!opened) {
        return StoreStatus::failure(*opened.error());
    }

    TransactionGuard& batch = **opened.value();
    const StoreStatus staged = stage(batch);
    if (!staged) {
        return staged;
    }

    const bool reindexes = static_cast<bool>(update_directory);
    StoreStatus committed = done();
    if (reindexes) {
        committed = stores.transactions.commit_character_change(batch);
    } else {
        committed = stores.transactions.commit_unindexed_change(batch);
    }

    if (storage_ports::published(committed)) {
        if (reindexes) {
            const bool applied = update_directory();
            if (applied) {
                indexed_revision = stores.transactions.character_revision();
            } else {
                indexed_revision.reset();
            }
        }
    } else if (*committed.error() == StoreError::RECOVERY_REQUIRED) {
        diagnostics.log(Severity::ERROR,
            "character change stored halfway, refusing changes until the index is rebuilt");
    }
    return committed;
}

StoreResult<CharacterRepository::UpdateDirectory> CharacterRepository::index_update(
    CharacterKey key, const CharacterRecord& character)
{
    using Update = StoreResult<UpdateDirectory>;
    const PlayerDirectory::Entry* const listed = directory.find(key.name);
    if (listed != nullptr && listed->persistent_id == character.persistent_id
        && listed->level == character.level) {
        // Another repository may have indexed the store while this character's file was missing or
        // different, so this index alone cannot show that nothing changes.
        const StoreResult<CharacterRecord> stored = stores.characters.load_character(key);
        if (!stored && !absent(stored)) {
            return Update::failure(*stored.error());
        }

        if (stored && stored.value()->persistent_id == character.persistent_id
            && stored.value()->level == character.level) {
            return Update::success(nullptr);
        }
    }
    return Update::success([this, key, &character]() -> bool {
        const bool updated = directory.update(key.name, character.persistent_id, character.level);
        if (!updated) {
            const std::uint64_t id_value = character.persistent_id.value();
            const std::string id_text = std::to_string(id_value);
            diagnostics.log(Severity::ERROR,
                "character directory failed to update committed character (id " + id_text
                    + "); marking index stale");
        }

        return updated;
    });
}

StoreResult<AccountRecord> CharacterRepository::load_owner(CharacterKey key) const
{
    const StoreResult<AccountRecord> account = stores.accounts.load_by_email(key.owner_email);
    if (!account) {
        return account;
    }

    const std::string normalized_name = normalize(key.name);
    if (!lists(*account.value(), normalized_name)) {
        return StoreResult<AccountRecord>::failure(StoreError::NOT_FOUND);
    }
    return account;
}

StoreStatus CharacterRepository::check_listed(CharacterKey key) const
{
    const StoreStatus current = stores.transactions.check_character_index(indexed_revision);
    if (!current) {
        return current;
    }

    if (!directory.listed_by(key.name, key.owner_email)) {
        return StoreStatus::failure(StoreError::NOT_FOUND);
    }

    if (directory.shared(key.name)) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }
    return done();
}

StoreStatus CharacterRepository::check_loaded_id(
    CharacterKey key, domain_ids::PersistentId persistent_id) const
{
    const PlayerDirectory::Entry* const listed = directory.find(key.name);
    bool agrees = false;
    if (listed != nullptr && listed->persistent_id.value() != 0) {
        agrees = listed->persistent_id == persistent_id;
    } else if (listed != nullptr) {
        // Nothing usable was saved when the index was built, so this save must be a new character.
        agrees = !directory.used_by_another(persistent_id, key.name);
    }

    if (!agrees) {
        return StoreStatus::failure(StoreError::INDEX_STALE);
    }
    return done();
}

StoreStatus CharacterRepository::check_save(
    CharacterKey key, const CharacterRecord& character) const
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const domain_ids::PersistentId persistent_id = character.persistent_id;
    const std::string character_key = normalize(character.name);
    const std::string expected_key = normalize(key.name);
    if (character_key != expected_key || persistent_id.value() == 0) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    // A character keeps its ID, even one that another character has too. One that was never saved
    // takes the ID of its first save.
    const domain_ids::PersistentId listed_id = directory.find(key.name)->persistent_id;
    bool allowed = listed_id == persistent_id;
    if (listed_id.value() == 0) {
        allowed = !directory.used_by_another(persistent_id, key.name);
    }

    if (!allowed) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }
    return done();
}

StoreStatus CharacterRepository::stage_character(TransactionGuard& batch,
    std::string_view owner_email, const CharacterRecord& character,
    const InventoryBundleRecord* inventory)
{
    const StoreStatus staged = stores.characters.save_character(batch, owner_email, character);
    if (!staged || inventory == nullptr) {
        return staged;
    }
    return stores.characters.save_inventory(batch, { owner_email, character.name }, *inventory);
}

StoreStatus CharacterRepository::stage_first_events(
    TransactionGuard& batch, CharacterKey key, const ExploitHistory& history)
{
    if (history.entries.empty()) {
        return done();
    }
    return stores.exploits.append(batch, key, history.entries);
}

} // namespace rots::character_repository
