#include "rots/character_repository/character_repository.h"

#include "rots/character_repository/old_enchantments.h"
#include "rots/persistence_codec/identity.h"

#include <algorithm>
#include <utility>

namespace rots::character_repository {
using diagnostic_log::Severity;
using persistence_codec::normalize;
using persistence_dto::AccountRecord;
using persistence_dto::BankVaultRecord;
using persistence_dto::CharacterRecord;
using persistence_dto::ExploitEntry;
using persistence_dto::ExploitHistory;
using persistence_dto::InventoryBundleRecord;
using persistence_dto::ObjectRecord;
using storage_ports::CharacterKey;
using storage_ports::CharacterStore;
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

    bool lists(const AccountRecord& account, const std::string& character_name)
    {
        return std::find(account.characters.begin(), account.characters.end(), character_name)
            != account.characters.end();
    }

    bool last_played(const AccountRecord& account, const std::string& character_name)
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
        set_link(in_out_account.character_links.emplace_back(), character_name);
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
        auto& characters = in_out_account.characters;
        characters.erase(
            std::remove(characters.begin(), characters.end(), character_name), characters.end());
        auto& links = in_out_account.character_links;
        links.erase(std::remove_if(links.begin(), links.end(),
                        [&character_name](const AccountRecord::Link& link) {
                            return link.character_name == character_name;
                        }),
            links.end());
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

            const auto enchantment = find_old_enchantment(traits, find_prototype);
            if (enchantment) {
                object.enchants.push_back(*enchantment);
            }
        }
    }

    // Brings the belongings of a character and its followers to the current schema. Returns
    // whether they were older.
    bool upgrade(
        InventoryBundleRecord& in_out_inventory, const world_catalog::PrototypeCatalog& prototypes)
    {
        if (in_out_inventory.schema_version != UNRECORDED_ENCHANTMENTS_SCHEMA) {
            return false;
        }

        const PrototypeLookup find_prototype
            = [&prototypes](std::int32_t item_number) -> std::optional<PrototypeTraits> {
            const auto* const prototype
                = prototypes.find_object(domain_ids::ObjVnum { item_number });
            if (prototype == nullptr) {
                return std::nullopt;
            }
            return PrototypeTraits { prototype->type,
                static_cast<bit_flags::BitFlags>(prototype->flags) };
        };
        record_old_enchantments(in_out_inventory.objects, find_prototype);
        for (InventoryBundleRecord::Follower& follower : in_out_inventory.followers) {
            record_old_enchantments(follower.objects, find_prototype);
        }
        in_out_inventory.schema_version = RECORDED_ENCHANTMENTS_SCHEMA;
        return true;
    }

    // Returns what ordering needs of the character saved for a roster name.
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
            row.points[index + 1] = profession.coeff != 0 ? profession.coeff : profession.points;
        }
        return row;
    }

} // namespace

StoreStatus CharacterRepository::rebuild_index()
{
    const auto accounts = stores.accounts.list_all();
    if (!accounts) {
        diagnostics.log(Severity::ERROR, "character index not rebuilt, accounts unreadable");
        return StoreStatus::failure(*accounts.error());
    }

    const auto saved_characters = stores.characters.scan_summaries();
    if (!saved_characters) {
        diagnostics.log(Severity::ERROR, "character index not rebuilt, characters unreadable");
        return StoreStatus::failure(*saved_characters.error());
    }

    const StoreStatus rebuilt = directory.rebuild(*accounts.value(), *saved_characters.value());
    if (!rebuilt) {
        diagnostics.log(
            Severity::ERROR, "character index not rebuilt, rosters and characters disagree");
        return rebuilt;
    }

    index_ready = true;
    return done();
}

const PlayerDirectory::Entry* CharacterRepository::find_player(std::string_view name) const
{
    return directory.find(name);
}

StoreResult<std::vector<RosterEntry>> CharacterRepository::roster(
    std::string_view owner_email, RosterSort sort, RosterFilter filter) const
{
    using Roster = StoreResult<std::vector<RosterEntry>>;
    const auto account = stores.accounts.load_by_email(owner_email);
    if (!account) {
        return Roster::failure(*account.error());
    }

    std::vector<RosterRow> rows;
    for (const std::string& name : account.value()->characters) {
        const auto character = stores.characters.load_character({ owner_email, name });
        RosterRow& row
            = rows.emplace_back(character ? make_row(*character.value()) : RosterRow { });
        row.name = name;
    }

    std::vector<RosterEntry> entries;
    for (const std::size_t position : order_roster(rows, sort, filter)) {
        const RosterRow& row = rows[position];
        entries.push_back({ std::string(row.name), row.level, row.race, row.readable });
    }
    return Roster::success(std::move(entries));
}

StoreResult<PlayerAggregate> CharacterRepository::load_for_login(CharacterKey key) const
{
    using Login = StoreResult<PlayerAggregate>;
    const auto account = load_owner(key);
    if (!account) {
        return Login::failure(*account.error());
    }

    const auto character = stores.characters.load_character(key);
    if (!character) {
        return Login::failure(*character.error());
    }

    const auto inventory = stores.characters.load_inventory(key);
    if (!inventory && !absent(inventory)) {
        return Login::failure(*inventory.error());
    }

    PlayerAggregate player { *account.value(), *character.value(), std::nullopt, false };
    if (inventory) {
        player.inventory = *inventory.value();
        player.inventory_upgraded = upgrade(*player.inventory, prototypes);
    }
    return Login::success(std::move(player));
}

StoreStatus CharacterRepository::create_character(std::string_view owner_email,
    const character_creation::InitialCharacterBundle& bundle, std::int64_t now)
{
    if (!index_ready) {
        return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
    }

    const CharacterRecord& character = bundle.character;
    if (!persistence_codec::valid_character_name(character.name)
        || character.persistent_id.value() == 0) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    if (directory.find(character.name) != nullptr) {
        return StoreStatus::failure(StoreError::ALREADY_EXISTS);
    }

    if (directory.used_by_another(character.persistent_id, character.name)) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }

    const auto loaded = stores.accounts.load_by_email(owner_email);
    if (!loaded) {
        return StoreStatus::failure(*loaded.error());
    }

    AccountRecord account = *loaded.value();
    add_to_roster(account, normalize(character.name));
    account.updated_at = now;

    const auto stage = [&](TransactionGuard& batch) {
        StoreStatus staged = stage_character(batch, owner_email, character, &bundle.inventory);
        if (staged) {
            staged = stage_first_events(batch, { owner_email, character.name }, bundle.exploits);
        }
        return staged ? stores.accounts.save(batch, account) : staged;
    };
    return commit(stage, [&] {
        directory.add(
            { character.name, std::string(owner_email), character.persistent_id, character.level });
    });
}

StoreStatus CharacterRepository::save(
    CharacterKey key, const CharacterRecord& character, const InventoryBundleRecord* inventory)
{
    const StoreStatus allowed = check_save(key, character);
    if (!allowed) {
        return allowed;
    }

    const auto stage = [&](TransactionGuard& batch) {
        return stage_character(batch, key.owner_email, character, inventory);
    };
    return commit(
        stage, [&] { directory.update(key.name, character.persistent_id, character.level); });
}

StoreStatus CharacterRepository::append_exploits(
    CharacterKey key, const std::vector<ExploitEntry>& events)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const auto stage
        = [&](TransactionGuard& batch) { return stores.exploits.append(batch, key, events); };
    return commit(stage, [] { });
}

StoreStatus CharacterRepository::commit_bank_transaction(CharacterKey key, VaultStore::Side side,
    const BankVaultRecord& vault, const CharacterRecord& character,
    const InventoryBundleRecord* inventory)
{
    const StoreStatus allowed = check_save(key, character);
    if (!allowed) {
        return allowed;
    }

    const auto account = load_owner(key);
    if (!account) {
        return StoreStatus::failure(*account.error());
    }

    const std::string& account_name = account.value()->account_name;
    const auto stage = [&](TransactionGuard& batch) {
        const StoreStatus staged = stores.vaults.save_vault(batch, account_name, side, vault);
        return staged ? stage_character(batch, key.owner_email, character, inventory) : staged;
    };
    return commit(
        stage, [&] { directory.update(key.name, character.persistent_id, character.level); });
}

StoreStatus CharacterRepository::record_last_played(CharacterKey key)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const auto loaded = load_owner(key);
    if (!loaded) {
        return StoreStatus::failure(*loaded.error());
    }

    const std::string character_name = normalize(key.name);
    if (last_played(*loaded.value(), character_name)) {
        return done();
    }

    AccountRecord account = *loaded.value();
    account.last_played_character = character_name;
    const auto stage
        = [&](TransactionGuard& batch) { return stores.accounts.save(batch, account); };
    return commit(stage, [] { });
}

StoreStatus CharacterRepository::rename_character(
    CharacterKey key, std::string_view new_name, std::int64_t now)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    if (!persistence_codec::valid_character_name(new_name)) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    if (directory.find(new_name) != nullptr) {
        return StoreStatus::failure(StoreError::ALREADY_EXISTS);
    }

    const auto owner = load_owner(key);
    if (!owner) {
        return StoreStatus::failure(*owner.error());
    }

    const auto saved = stores.characters.load_character(key);
    if (!saved) {
        return StoreStatus::failure(*saved.error());
    }

    const auto inventory = stores.characters.load_inventory(key);
    if (!inventory && !absent(inventory)) {
        return StoreStatus::failure(*inventory.error());
    }

    const auto history = stores.exploits.load_history(key);
    if (!history && !absent(history)) {
        return StoreStatus::failure(*history.error());
    }

    AccountRecord account = *owner.value();
    rename_on_roster(account, normalize(key.name), normalize(new_name));
    account.updated_at = now;
    CharacterRecord character = *saved.value();
    character.name = new_name;

    const auto stage = [&](TransactionGuard& batch) {
        StoreStatus staged = stage_character(batch, key.owner_email, character, inventory.value());
        if (staged && history) {
            staged = stage_first_events(batch, { key.owner_email, new_name }, *history.value());
        }

        if (staged) {
            staged = stores.characters.delete_character(batch, key, CharacterStore::Removal::ERASE);
        }
        return staged ? stores.accounts.save(batch, account) : staged;
    };
    return commit(stage, [&] { directory.rename(key.name, new_name); });
}

StoreStatus CharacterRepository::delete_character(
    CharacterKey key, CharacterStore::Removal removal, std::int64_t now)
{
    const StoreStatus listed = check_listed(key);
    if (!listed) {
        return listed;
    }

    const auto owner = load_owner(key);
    if (!owner) {
        return StoreStatus::failure(*owner.error());
    }

    AccountRecord account = *owner.value();
    remove_from_roster(account, normalize(key.name));
    account.updated_at = now;

    const bool only_listed = nothing_saved(key);
    const auto stage = [&](TransactionGuard& batch) {
        const StoreStatus staged
            = only_listed ? done() : stores.characters.delete_character(batch, key, removal);
        return staged ? stores.accounts.save(batch, account) : staged;
    };
    return commit(stage, [&] { directory.remove(key.name); });
}

StoreStatus CharacterRepository::commit(
    const StageChange& stage, const std::function<void()>& update_directory)
{
    const auto opened = stores.transactions.begin_write();
    if (!opened) {
        return StoreStatus::failure(*opened.error());
    }

    TransactionGuard& batch = **opened.value();
    const StoreStatus staged = stage(batch);
    if (!staged) {
        return staged;
    }

    const StoreStatus committed = batch.commit();
    if (storage_ports::published(committed)) {
        update_directory();
    } else if (*committed.error() == StoreError::RECOVERY_REQUIRED) {
        index_ready = false;
        diagnostics.log(Severity::ERROR,
            "character change stored halfway, refusing changes until the index is rebuilt");
    }
    return committed;
}

StoreResult<AccountRecord> CharacterRepository::load_owner(CharacterKey key) const
{
    const auto account = stores.accounts.load_by_email(key.owner_email);
    if (account && !lists(*account.value(), normalize(key.name))) {
        return StoreResult<AccountRecord>::failure(StoreError::NOT_FOUND);
    }
    return account;
}

StoreStatus CharacterRepository::check_listed(CharacterKey key) const
{
    if (!index_ready) {
        return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
    }

    const PlayerDirectory::Entry* const listed = directory.find(key.name);
    if (listed == nullptr || listed->owner_email != key.owner_email) {
        return StoreStatus::failure(StoreError::NOT_FOUND);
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
    if (normalize(character.name) != normalize(key.name) || persistent_id.value() == 0) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    // A listed character that was never saved takes the ID of its first save.
    const domain_ids::PersistentId listed_id = directory.find(key.name)->persistent_id;
    const bool replaced = listed_id.value() != 0 && listed_id != persistent_id;
    if (replaced || directory.used_by_another(persistent_id, key.name)) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }
    return done();
}

bool CharacterRepository::nothing_saved(CharacterKey key) const
{
    return absent(stores.characters.load_character(key))
        && absent(stores.characters.load_inventory(key))
        && absent(stores.exploits.load_history(key));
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
