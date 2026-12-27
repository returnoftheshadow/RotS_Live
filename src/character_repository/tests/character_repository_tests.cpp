#include "memory_stores.h"
#include "rots/character_repository/character_repository.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace rots::character_repository;
using namespace rots::persistence_dto;
using namespace rots::roster_order;
using namespace rots::storage_ports;
using rots::character_repository::testing_support::MemoryStores;
using rots::character_repository::testing_support::Records;
using rots::character_repository::testing_support::to_text;
using rots::domain_ids::MobVnum;
using rots::domain_ids::ObjVnum;
using rots::domain_ids::PersistentId;
using rots::domain_ids::RoomRnum;
using rots::domain_ids::RoomVnum;

static_assert(!std::is_copy_constructible_v<CharacterRepository>);
static_assert(!std::is_move_constructible_v<CharacterRepository>);

const std::string FIRST_EMAIL = "one@example.com";
const std::string SECOND_EMAIL = "two@example.com";
constexpr CharacterKey ARAGORN { "one@example.com", "Aragorn" };
constexpr CharacterKey LEGOLAS { "one@example.com", "Legolas" };
constexpr CharacterKey GIMLI { "two@example.com", "Gimli" };
// On the first account's roster, but never saved.
constexpr CharacterKey SAM { "one@example.com", "Sam" };
constexpr std::int64_t NOW = 5000;

// Number of the weapon whose prototype is always loaded.
constexpr std::int32_t SWORD = 1001;
// Number of a weapon whose prototype is missing until add_later_sword is called.
constexpr std::int32_t LATER_SWORD = 1002;

// Knows one weapon, and a second once it is added.
class FewSwords final : public rots::world_catalog::PrototypeCatalog {
public:
    // Initializes the always-present SWORD weapon prototype.
    FewSwords()
    {
        sword.number = ObjVnum { SWORD };
        sword.type = 5; // ITEM_WEAPON
    }

    // Registers the LATER_SWORD weapon prototype in the catalog.
    void add_later_sword()
    {
        later_sword = sword;
        later_sword->number = ObjVnum { LATER_SWORD };
    }

    const WorldObjDef* find_object(ObjVnum number) const override
    {
        if (later_sword && number == later_sword->number) {
            return &*later_sword;
        }

        if (number == sword.number) {
            return &sword;
        }
        return nullptr;
    }
    const WorldMobDef* find_mobile(MobVnum) const override { return nullptr; }
    RoomRnum resolve_load_room(RoomVnum) const override { return RoomRnum { -1 }; }

private:
    WorldObjDef sword; // The prototype numbered SWORD.
    std::optional<WorldObjDef> later_sword; // The prototype numbered LATER_SWORD, once added.
};

// Keeps every message, one a line, along with its severity.
class MessageLog final : public rots::diagnostic_log::DiagnosticLogger {
public:
    // Appends message and records severity.
    void log(rots::diagnostic_log::Severity severity, std::string_view message) noexcept override
    {
        severities.push_back(severity);
        text.append(message).append("\n");
    }

    std::vector<rots::diagnostic_log::Severity> severities; // Severity of each logged message.
    std::string text; // Messages so far.
};

CharacterRecord make_character(const std::string& name, std::uint64_t number, int level)
{
    CharacterRecord character;
    character.name = name;
    character.persistent_id = PersistentId { number };
    character.level = level;
    return character;
}

InventoryBundleRecord make_inventory(int gold)
{
    InventoryBundleRecord inventory;
    inventory.gold = gold;
    return inventory;
}

ExploitHistory make_history(const std::vector<std::string>& events)
{
    ExploitHistory history;
    for (const std::string& event : events) {
        history.entries.emplace_back().victim_name = event;
    }
    return history;
}

InitialCharacterBundle make_bundle(const std::string& name, std::uint64_t number)
{
    return { make_character(name, number, 1), make_inventory(5), make_history({ "born" }) };
}

// Returns an enchanted copy of the sword saved before enchantments were recorded.
ObjectRecord make_enchanted_sword()
{
    ObjectRecord sword;
    sword.prototype = ObjVnum { SWORD };
    sword.extra_flags = (1U << 6) | (1U << 10); // ITEM_MAGIC, and ITEM_ANTI_EVIL for a good caster
    sword.affects[0].location = 18; // APPLY_OB
    sword.affects[0].modifier = 6;
    return sword;
}

void add_to_roster(AccountRecord& in_out_account, const std::string& name)
{
    in_out_account.characters.push_back(name);
    AccountRecord::Link& link = in_out_account.character_links.emplace_back();
    link.character_name = name;
    link.character_path = name + ".character.json";
    link.object_path = name + ".objects.json";
    link.exploits_path = name + ".exploits.json";
}

// Returns why an operation failed, or nothing when it succeeded.
template <class Value>
std::optional<StoreError> error_of(const StoreResult<Value>& result)
{
    if (result) {
        return std::nullopt;
    }
    return *result.error();
}

// One change a test can make to the fixture's records.
struct Change {
    std::string name; // Shown when the test fails.
    std::function<StoreStatus(CharacterRepository&)> run; // Makes the change.
};

// Returns one of every change, each of which succeeds on the fixture's records.
std::vector<Change> all_changes()
{
    return {
        { "create_character",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.create_character(SECOND_EMAIL, make_bundle("Boromir", 9), NOW);
            } },
        { "save",
            [](CharacterRepository& repository) -> StoreStatus {
                const InventoryBundleRecord inventory = make_inventory(77);
                return repository.save(ARAGORN, make_character("Aragorn", 1, 11), &inventory);
            } },
        { "append_exploits",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.append_exploits(ARAGORN, make_history({ "newest" }).entries);
            } },
        { "commit_bank_transaction",
            [](CharacterRepository& repository) -> StoreStatus {
                const InventoryBundleRecord inventory = make_inventory(77);
                BankVaultRecord vault;
                vault.coins = 23;
                return repository.commit_bank_transaction(ARAGORN, VaultStore::Side::LIGHT, vault,
                    make_character("Aragorn", 1, 11), &inventory);
            } },
        { "record_last_played",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.record_last_played(LEGOLAS);
            } },
        { "rename_character",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.rename_character(ARAGORN, "Strider", NOW);
            } },
        { "remove_unsaved",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.delete_character(SAM, CharacterStore::Removal::ARCHIVE, NOW);
            } },
        { "delete_character",
            [](CharacterRepository& repository) -> StoreStatus {
                return repository.delete_character(ARAGORN, CharacterStore::Removal::ARCHIVE, NOW);
            } },
    };
}

// Account "first" owns Aragorn, its last played character, Legolas and the unsaved Sam; account
// "second" owns Gimli. Only Aragorn has belongings and a history. The index is built.
struct World {
    World()
    {
        AccountRecord first;
        first.account_name = "first";
        first.normalized_email = FIRST_EMAIL;
        first.updated_at = 100;
        first.last_played_character = "aragorn";
        add_to_roster(first, "aragorn");
        add_to_roster(first, "legolas");
        add_to_roster(first, "sam");
        AccountRecord second;
        second.account_name = "second";
        second.normalized_email = SECOND_EMAIL;
        second.updated_at = 200;
        add_to_roster(second, "gimli");
        Records& records = stores.records;
        records.accounts = { { FIRST_EMAIL, first }, { SECOND_EMAIL, second } };
        records.characters = { { FIRST_EMAIL + "/aragorn", make_character("Aragorn", 1, 10) },
            { FIRST_EMAIL + "/legolas", make_character("Legolas", 2, 20) },
            { SECOND_EMAIL + "/gimli", make_character("Gimli", 3, 30) } };
        records.inventories = { { FIRST_EMAIL + "/aragorn", make_inventory(50) } };
        records.histories = { { FIRST_EMAIL + "/aragorn", make_history({ "late", "early" }) } };
        EXPECT_TRUE(repository.rebuild_index());
        stores.calls = 0;
    }

    // Returns "name owner id level" for each of the fixture's names the index knows.
    std::string index_text() const
    {
        const std::vector<std::string> known_names {
            "aragorn", "legolas", "sam", "gimli", "boromir", "strider"
        };
        std::string text;
        for (const std::string& name : known_names) {
            const PlayerDirectory::Entry* const entry = repository.find_player(name);
            if (entry != nullptr) {
                text += name + " " + entry->owner_email + " "
                    + std::to_string(entry->persistent_id.value()) + " "
                    + std::to_string(entry->level) + "\n";
            }
        }
        return text;
    }

    MemoryStores stores; // The records.
    FewSwords prototypes; // The world.
    MessageLog messages; // What the repository logged.
    // Under test.
    CharacterRepository repository { { stores, stores, stores, stores, stores }, prototypes,
        messages };
};

// Runs a repository over World's records.
class CharacterRepositoryTest : public testing::Test {
protected:
    // Returns mutable access to the fixture's in-memory records.
    Records& records() { return world.stores.records; }

    // Expects the change to be refused with error and to leave the records and the index alone.
    void expect_refused(const StoreStatus& result, StoreError error)
    {
        EXPECT_EQ(error_of(result), error);
        EXPECT_EQ(to_text(records()), records_before);
        EXPECT_EQ(world.index_text(), index_before);
    }

    World world; // The fixture's records with the repository over them.
    CharacterRepository& repository = world.repository; // Under test.
    std::string records_before = to_text(world.stores.records); // As the test began.
    std::string index_before = world.index_text(); // As the test began.
};

TEST_F(CharacterRepositoryTest, NothingIsChangedOrReadBeforeTheFirstIndex)
{
    const std::vector<Change> changes = all_changes();
    for (const Change& change : changes) {
        SCOPED_TRACE(change.name);
        CharacterRepository unindexed(
            { world.stores, world.stores, world.stores, world.stores, world.stores },
            world.prototypes, world.messages);
        const StoreStatus attempted = change.run(unindexed);
        EXPECT_EQ(error_of(attempted), StoreError::INDEX_STALE);
        EXPECT_EQ(unindexed.find_player("aragorn"), nullptr);
    }
    EXPECT_EQ(world.stores.calls, 0);
}

TEST_F(CharacterRepositoryTest, TheIndexFindsEveryListedCharacterInAnyCase)
{
    EXPECT_EQ(world.index_text(),
        "aragorn one@example.com 1 10\nlegolas one@example.com 2 20\nsam one@example.com 0 0\n"
        "gimli two@example.com 3 30\n");
    ASSERT_NE(repository.find_player("GIMLI"), nullptr);
    EXPECT_EQ(repository.find_player("GIMLI")->name, "gimli");
    EXPECT_EQ(repository.find_player("boromir"), nullptr);
}

TEST_F(CharacterRepositoryTest, ASecondWriterMustRebuildBeforeReusingANameOrId)
{
    MemoryStores& stores = world.stores;
    CharacterRepository second(
        { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
    ASSERT_TRUE(second.rebuild_index());
    ASSERT_TRUE(repository.create_character(FIRST_EMAIL, make_bundle("Boromir", 9), NOW));
    const std::string after_create = to_text(records());
    stores.calls = 0;
    const InitialCharacterBundle duplicate_name = make_bundle("Boromir", 8);
    const InitialCharacterBundle duplicate_id = make_bundle("Frodo", 9);
    const StoreStatus stale_name = second.create_character(SECOND_EMAIL, duplicate_name, NOW);
    EXPECT_EQ(error_of(stale_name), StoreError::INDEX_STALE);
    const StoreStatus stale_id = second.create_character(SECOND_EMAIL, duplicate_id, NOW);
    EXPECT_EQ(error_of(stale_id), StoreError::INDEX_STALE);
    EXPECT_EQ(stores.calls, 0);
    EXPECT_EQ(to_text(records()), after_create);
    ASSERT_TRUE(second.rebuild_index());
    const StoreStatus existing_name = second.create_character(SECOND_EMAIL, duplicate_name, NOW);
    EXPECT_EQ(error_of(existing_name), StoreError::ALREADY_EXISTS);
    const StoreStatus existing_id = second.create_character(SECOND_EMAIL, duplicate_id, NOW);
    EXPECT_EQ(error_of(existing_id), StoreError::CONFLICT);
}

TEST_F(CharacterRepositoryTest, AWriteThatLeavesTheIndexAloneDoesNotBlockAnotherWriter)
{
    MemoryStores& stores = world.stores;
    CharacterRepository second(
        { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
    ASSERT_TRUE(second.rebuild_index());
    const InventoryBundleRecord inventory = make_inventory(60);
    ASSERT_TRUE(repository.append_exploits(ARAGORN, make_history({ "newest" }).entries));
    ASSERT_TRUE(repository.record_last_played(LEGOLAS));
    ASSERT_TRUE(repository.save(ARAGORN, make_character("Aragorn", 1, 10), &inventory));
    ASSERT_TRUE(repository.commit_bank_transaction(ARAGORN, VaultStore::Side::LIGHT, { },
        make_character("Aragorn", 1, 10), &inventory));
    EXPECT_EQ(world.index_text(), index_before);
    EXPECT_TRUE(repository.index_current());
    ASSERT_TRUE(second.save(GIMLI, make_character("Gimli", 3, 30), nullptr));

    // A new level, or the first save of a listed character, does change the index.
    ASSERT_TRUE(repository.save(ARAGORN, make_character("Aragorn", 1, 11), nullptr));
    EXPECT_FALSE(second.index_current());
    ASSERT_TRUE(second.rebuild_index());
    ASSERT_TRUE(second.save(SAM, make_character("Sam", 4, 0), nullptr));
    EXPECT_FALSE(repository.index_current());
}

TEST(CharacterRepositoryRestoration, SavingACharacterWhoseFileVanishedExpiresOtherIndexes)
{
    const CharacterRecord legolas = make_character("Legolas", 2, 20);
    const std::vector<Change> saves {
        { "save",
            [&legolas](CharacterRepository& repository) -> StoreStatus {
                return repository.save(LEGOLAS, legolas, nullptr);
            } },
        { "commit_bank_transaction",
            [&legolas](CharacterRepository& repository) -> StoreStatus {
                return repository.commit_bank_transaction(
                    LEGOLAS, VaultStore::Side::LIGHT, { }, legolas, nullptr);
            } },
    };
    for (const Change& save : saves) {
        SCOPED_TRACE(save.name);
        World world;
        MemoryStores& stores = world.stores;
        CharacterRepository second(
            { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
        stores.records.characters.erase(FIRST_EMAIL + "/legolas");
        ASSERT_TRUE(second.rebuild_index());
        ASSERT_EQ(second.find_player("legolas")->persistent_id, PersistentId { 0u });

        // The first repository's own index still holds the ID and level it saves.
        ASSERT_TRUE(save.run(world.repository));
        EXPECT_TRUE(world.repository.index_current());
        const InitialCharacterBundle same_id = make_bundle("Boromir", 2);
        const StoreStatus stale_create = second.create_character(SECOND_EMAIL, same_id, NOW);
        EXPECT_EQ(error_of(stale_create), StoreError::INDEX_STALE);
        ASSERT_TRUE(second.rebuild_index());
        const StoreStatus conflict_create = second.create_character(SECOND_EMAIL, same_id, NOW);
        EXPECT_EQ(error_of(conflict_create), StoreError::CONFLICT);
    }
}

TEST_F(CharacterRepositoryTest, AFailedReadOfTheStoredCharacterStopsASaveThatKeepsItsIdAndLevel)
{
    const CharacterRecord unchanged = make_character("Aragorn", 1, 10);
    const std::vector<Change> saves {
        { "save",
            [&unchanged](CharacterRepository& repository) -> StoreStatus {
                return repository.save(ARAGORN, unchanged, nullptr);
            } },
        { "commit_bank_transaction",
            [&unchanged](CharacterRepository& repository) -> StoreStatus {
                return repository.commit_bank_transaction(
                    ARAGORN, VaultStore::Side::LIGHT, { }, unchanged, nullptr);
            } },
    };
    MemoryStores& stores = world.stores;
    const std::uint64_t revision = stores.character_revision();
    stores.character_loads_fail = true;
    for (const Change& save : saves) {
        SCOPED_TRACE(save.name);
        const int batches = stores.batches;
        const StoreStatus failed_save = save.run(repository);
        EXPECT_EQ(error_of(failed_save), StoreError::IO_FAILURE);
        EXPECT_EQ(stores.batches, batches) << "no batch may open";
        EXPECT_EQ(stores.character_revision(), revision);
        EXPECT_EQ(to_text(records()), records_before);
        EXPECT_EQ(world.index_text(), index_before);
    }
    stores.character_loads_fail = false;
    for (const Change& save : saves) {
        EXPECT_TRUE(save.run(repository)) << save.name;
    }
}

TEST_F(CharacterRepositoryTest, AFailedRebuildKeepsTheSnapshotButBlocksChanges)
{
    MemoryStores& stores = world.stores;
    CharacterRepository second(
        { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
    ASSERT_TRUE(second.rebuild_index());
    for (const int failing_call : { 1, 2 }) {
        ASSERT_TRUE(repository.index_current());
        ASSERT_TRUE(second.index_current());
        stores.calls = 0;
        stores.failing_call = failing_call;
        const StoreStatus rebuilt = repository.rebuild_index();
        EXPECT_EQ(error_of(rebuilt), StoreError::IO_FAILURE);
        const StoreStatus primary_stale = repository.record_last_played(LEGOLAS);
        EXPECT_EQ(error_of(primary_stale), StoreError::INDEX_STALE);
        const StoreStatus secondary_stale = second.record_last_played(LEGOLAS);
        EXPECT_EQ(error_of(secondary_stale), StoreError::INDEX_STALE);
        stores.failing_call = 0;
        ASSERT_TRUE(repository.rebuild_index());
        ASSERT_TRUE(second.rebuild_index());
    }
    ASSERT_TRUE(repository.index_current());
    ASSERT_TRUE(second.index_current());
    records().characters[SECOND_EMAIL + "/boromir"] = make_character("Boromir", 9, 1);
    const StoreStatus faulty_rebuild = repository.rebuild_index();
    EXPECT_EQ(error_of(faulty_rebuild), StoreError::CORRUPT_DATA)
        << "a store must not return a character that its account does not list";
    EXPECT_EQ(world.messages.text,
        "character index not rebuilt, accounts unreadable\n"
        "character index not rebuilt, characters unreadable\n"
        "character index not rebuilt, rosters and characters disagree\n");

    EXPECT_EQ(world.index_text(), index_before);
    stores.calls = 0;
    const std::vector<Change> changes = all_changes();
    for (const Change& change : changes) {
        const StoreStatus primary_result = change.run(repository);
        EXPECT_EQ(error_of(primary_result), StoreError::INDEX_STALE);
        const StoreStatus secondary_result = change.run(second);
        EXPECT_EQ(error_of(secondary_result), StoreError::INDEX_STALE);
    }
    EXPECT_EQ(stores.calls, 0);
}

TEST_F(CharacterRepositoryTest, ACharacterFiledUnderAnotherAccountThanItsOwnersStopsTheIndex)
{
    std::map<std::string, CharacterRecord, std::less<>>& characters = records().characters;
    characters[SECOND_EMAIL + "/legolas"] = characters[FIRST_EMAIL + "/legolas"];
    characters.erase(FIRST_EMAIL + "/legolas");
    const StoreStatus rebuilt = repository.rebuild_index();
    EXPECT_EQ(error_of(rebuilt), StoreError::CORRUPT_DATA);
    EXPECT_EQ(world.messages.text,
        "character index not rebuilt, rosters and characters disagree\n");
    EXPECT_EQ(world.index_text(), index_before);
}

TEST_F(CharacterRepositoryTest, ALoginLoadsTheAccountTheCharacterAndItsBelongings)
{
    const StoreResult<PlayerAggregate> player = repository.load_for_login({ FIRST_EMAIL, "ARAGORN" });
    ASSERT_TRUE(player);
    EXPECT_EQ(player.value()->account.account_name, "first");
    EXPECT_EQ(player.value()->character.persistent_id.value(), 1u);
    ASSERT_TRUE(player.value()->inventory);
    EXPECT_EQ(player.value()->inventory->gold, 50);
    EXPECT_FALSE(player.value()->inventory_upgraded);

    const StoreResult<PlayerAggregate> without_belongings = repository.load_for_login(LEGOLAS);
    ASSERT_TRUE(without_belongings);
    EXPECT_EQ(without_belongings.value()->character.name, "Legolas");
    EXPECT_FALSE(without_belongings.value()->inventory);
    EXPECT_FALSE(without_belongings.value()->inventory_upgraded);
    EXPECT_EQ(world.stores.batches, 0);
}

TEST_F(CharacterRepositoryTest, ALoginIsRefusedWhateverPartIsMissingOrUnreadable)
{
    const auto login_error = [this](CharacterKey key) -> std::optional<StoreError> {
        const StoreResult<PlayerAggregate> loaded = repository.load_for_login(key);
        return error_of(loaded);
    };
    EXPECT_EQ(login_error({ SECOND_EMAIL, "aragorn" }), StoreError::NOT_FOUND);
    EXPECT_EQ(login_error({ FIRST_EMAIL, "gimli" }), StoreError::NOT_FOUND);
    EXPECT_EQ(login_error({ "nobody@example.com", "aragorn" }), StoreError::NOT_FOUND);
    EXPECT_EQ(login_error(SAM), StoreError::NOT_FOUND);

    for (const int failing_call : { 1, 2, 3 }) {
        world.stores.calls = 0;
        world.stores.failing_call = failing_call;
        EXPECT_EQ(login_error(ARAGORN), StoreError::IO_FAILURE) << failing_call;
    }
    EXPECT_EQ(world.stores.calls, 3);

    // A saved character its account no longer lists cannot be played.
    records().accounts[FIRST_EMAIL].characters = { "legolas" };
    EXPECT_EQ(login_error(ARAGORN), StoreError::NOT_FOUND);
}

TEST_F(CharacterRepositoryTest, ALoginNamesOldEnchantmentsOnceAndStoresNothing)
{
    InventoryBundleRecord& stored = records().inventories[FIRST_EMAIL + "/aragorn"];
    stored.schema_version = 1;
    stored.objects = { make_enchanted_sword(), ObjectRecord { } };
    stored.followers.emplace_back().objects = { make_enchanted_sword() };

    const StoreResult<PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_TRUE(player.value()->inventory_upgraded);
    ASSERT_TRUE(player.value()->inventory);
    const InventoryBundleRecord& upgraded = *player.value()->inventory;
    EXPECT_EQ(upgraded.schema_version, 2u);
    ASSERT_EQ(upgraded.objects[0].enchants.size(), 1u);
    EXPECT_EQ(upgraded.objects[0].enchants[0].type, 1);
    EXPECT_EQ(upgraded.objects[0].enchants[0].alignment, 1);
    EXPECT_EQ(upgraded.objects[0].enchants[0].amount, 6);
    EXPECT_TRUE(upgraded.objects[1].enchants.empty());
    EXPECT_EQ(upgraded.followers[0].objects[0].enchants.size(), 1u);
    EXPECT_EQ(stored.schema_version, 1u);
    EXPECT_TRUE(stored.objects[0].enchants.empty());
    EXPECT_EQ(world.stores.batches, 0);

    const CharacterRecord character = player.value()->character;
    ASSERT_TRUE(repository.save(ARAGORN, character, &upgraded));
    const StoreResult<PlayerAggregate> again = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(again);
    EXPECT_FALSE(again.value()->inventory_upgraded);
    EXPECT_EQ(again.value()->inventory->objects[0].enchants.size(), 1u);
}

TEST_F(CharacterRepositoryTest, AnOldSaveKeepsItsSchemaWhileAnEnchantedObjectHasNoPrototype)
{
    InventoryBundleRecord& stored = records().inventories[FIRST_EMAIL + "/aragorn"];
    stored.schema_version = 1;
    ObjectRecord unknown_sword = make_enchanted_sword();
    unknown_sword.prototype = ObjVnum { LATER_SWORD };
    stored.objects = { unknown_sword, make_enchanted_sword() };
    stored.followers.emplace_back().objects = { make_enchanted_sword() };

    const StoreResult<PlayerAggregate> partly_named = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(partly_named);
    EXPECT_FALSE(partly_named.value()->inventory_upgraded);
    const InventoryBundleRecord inventory = *partly_named.value()->inventory;
    EXPECT_EQ(inventory.schema_version, 1u);
    EXPECT_TRUE(inventory.objects[0].enchants.empty());
    EXPECT_EQ(inventory.objects[1].enchants.size(), 1u);
    EXPECT_EQ(inventory.followers[0].objects[0].enchants.size(), 1u);
    EXPECT_EQ(world.messages.text,
        "old inventory not upgraded, an object that looks enchanted has no prototype\n");

    // Saving that loses nothing: with the whole world loaded, the last one is named too.
    const CharacterRecord character = partly_named.value()->character;
    ASSERT_TRUE(repository.save(ARAGORN, character, &inventory));
    world.prototypes.add_later_sword();
    const StoreResult<PlayerAggregate> upgraded = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(upgraded);
    EXPECT_TRUE(upgraded.value()->inventory_upgraded);
    EXPECT_EQ(upgraded.value()->inventory->schema_version, 2u);
    ASSERT_EQ(upgraded.value()->inventory->objects[0].enchants.size(), 1u);
    EXPECT_EQ(upgraded.value()->inventory->objects[0].enchants[0].alignment, 1);
    EXPECT_EQ(upgraded.value()->inventory->objects[1].enchants.size(), 1u) << "named only once";
    EXPECT_EQ(upgraded.value()->inventory->followers[0].objects[0].enchants.size(), 1u);
}

TEST_F(CharacterRepositoryTest, AnOldSaveWithAPlainObjectOfNoPrototypeIsUpgraded)
{
    InventoryBundleRecord& stored = records().inventories[FIRST_EMAIL + "/aragorn"];
    stored.schema_version = 1;
    stored.objects.emplace_back().prototype = ObjVnum { LATER_SWORD };
    const StoreResult<PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_TRUE(player.value()->inventory_upgraded);
    EXPECT_EQ(world.messages.text, "");
}

TEST_F(CharacterRepositoryTest, AFollowersObjectWithoutAPrototypeAlsoKeepsTheOldSchema)
{
    InventoryBundleRecord& stored = records().inventories[FIRST_EMAIL + "/aragorn"];
    stored.schema_version = 1;
    ObjectRecord unknown_sword = make_enchanted_sword();
    unknown_sword.prototype = ObjVnum { LATER_SWORD };
    stored.followers.emplace_back().objects = { unknown_sword };
    const StoreResult<PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_FALSE(player.value()->inventory_upgraded);
    EXPECT_EQ(player.value()->inventory->schema_version, 1u);
}

TEST_F(CharacterRepositoryTest, AnOldSaveWithoutEnchantmentsIsUpgradedAndACurrentOneNeverIs)
{
    InventoryBundleRecord& stored = records().inventories[FIRST_EMAIL + "/aragorn"];
    stored.schema_version = 1;
    const StoreResult<PlayerAggregate> plain = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(plain);
    EXPECT_TRUE(plain.value()->inventory_upgraded);
    EXPECT_EQ(plain.value()->inventory->schema_version, 2u);

    stored.schema_version = 2;
    stored.objects = { make_enchanted_sword() };
    const StoreResult<PlayerAggregate> current = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(current);
    EXPECT_FALSE(current.value()->inventory_upgraded);
    EXPECT_TRUE(current.value()->inventory->objects[0].enchants.empty());
}

TEST_F(CharacterRepositoryTest, ARosterIsOrderedFromTheSavedCharacters)
{
    std::map<std::string, CharacterRecord, std::less<>>& characters = records().characters;
    characters[FIRST_EMAIL + "/legolas"].race = 3;
    // A profession saved by its points alone counts as much.
    characters[FIRST_EMAIL + "/aragorn"].professions[3].points = 30;
    characters[FIRST_EMAIL + "/aragorn"].professions[0].coeff = 20;
    characters[FIRST_EMAIL + "/legolas"].professions[2].coeff = 30;

    const StoreResult<std::vector<RosterEntry>> by_level = repository.roster(FIRST_EMAIL, RosterSort::LEVEL, RosterFilter::NONE);
    ASSERT_TRUE(by_level);
    ASSERT_EQ(by_level.value()->size(), 3u);
    const RosterEntry& highest = by_level.value()->front();
    EXPECT_EQ(highest.name, "legolas");
    EXPECT_EQ(highest.level, 20);
    EXPECT_EQ(highest.race, 3);
    EXPECT_TRUE(highest.readable);
    EXPECT_EQ((*by_level.value())[1].name, "aragorn");
    const RosterEntry& unsaved = by_level.value()->back();
    EXPECT_EQ(unsaved.name, "sam");
    EXPECT_FALSE(unsaved.readable);

    const std::vector<std::pair<RosterFilter, std::string>> filters {
        { RosterFilter::WARRIOR, "aragorn" }, { RosterFilter::RANGER, "legolas" }
    };
    for (const auto& [filter, expected] : filters) {
        const StoreResult<std::vector<RosterEntry>> kept = repository.roster(FIRST_EMAIL, RosterSort::ACCOUNT, filter);
        ASSERT_TRUE(kept);
        ASSERT_EQ(kept.value()->size(), 1u) << expected;
        EXPECT_EQ(kept.value()->front().name, expected);
    }
    const StoreResult<std::vector<RosterEntry>> unknown_roster
        = repository.roster("nobody@example.com", RosterSort::LEVEL, RosterFilter::NONE);
    EXPECT_EQ(error_of(unknown_roster), StoreError::NOT_FOUND);
}

TEST_F(CharacterRepositoryTest, ANewCharacterIsStoredWithItsRosterLinkInOneBatch)
{
    ASSERT_TRUE(repository.create_character(SECOND_EMAIL, make_bundle("Boromir", 9), NOW));
    EXPECT_EQ(world.stores.batches, 1);
    const AccountRecord& account = records().accounts[SECOND_EMAIL];
    EXPECT_EQ(account.characters, (std::vector<std::string> { "gimli", "boromir" }));
    EXPECT_EQ(account.updated_at, NOW);
    EXPECT_EQ(account.last_played_character, "");
    ASSERT_EQ(account.character_links.size(), 2u);
    const AccountRecord::Link& link = account.character_links.back();
    EXPECT_EQ(link.character_name, "boromir");
    EXPECT_EQ(link.character_path, "boromir.character.json");
    EXPECT_EQ(link.object_path, "boromir.objects.json");
    EXPECT_EQ(link.exploits_path, "boromir.exploits.json");
    EXPECT_EQ(records().characters[SECOND_EMAIL + "/boromir"].name, "Boromir");
    EXPECT_EQ(records().inventories[SECOND_EMAIL + "/boromir"].gold, 5);
    ASSERT_EQ(records().histories[SECOND_EMAIL + "/boromir"].entries.size(), 1u);
    EXPECT_EQ(records().histories[SECOND_EMAIL + "/boromir"].entries[0].victim_name, "born");
    EXPECT_EQ(world.index_text(), index_before + "boromir two@example.com 9 1\n");
}

TEST_F(CharacterRepositoryTest, ANewCharacterMayHaveNoHistory)
{
    InitialCharacterBundle bundle = make_bundle("Boromir", 9);
    bundle.exploits.entries.clear();
    ASSERT_TRUE(repository.create_character(SECOND_EMAIL, bundle, NOW));
    EXPECT_EQ(records().histories.count(SECOND_EMAIL + "/boromir"), 0u);
}

TEST_F(CharacterRepositoryTest, ANameOrIdAnyAccountUsesCannotBeCreatedAgain)
{
    const auto create
        = [this](const std::string& email, const std::string& name,
              std::uint64_t number) -> StoreStatus {
        return repository.create_character(email, make_bundle(name, number), NOW);
    };
    expect_refused(create(SECOND_EMAIL, "ARAGORN", 9), StoreError::ALREADY_EXISTS);
    expect_refused(create(FIRST_EMAIL, "aragorn", 9), StoreError::ALREADY_EXISTS);
    expect_refused(create(SECOND_EMAIL, "sam", 9), StoreError::ALREADY_EXISTS);
    expect_refused(create(SECOND_EMAIL, "Boromir", 1), StoreError::CONFLICT);
    expect_refused(create(SECOND_EMAIL, "Boromir", 0), StoreError::INVALID_ARGUMENT);
    expect_refused(create(SECOND_EMAIL, "Boro mir", 9), StoreError::INVALID_ARGUMENT);
    expect_refused(create(SECOND_EMAIL, "", 9), StoreError::INVALID_ARGUMENT);
    EXPECT_EQ(world.stores.calls, 0);
    expect_refused(create("nobody@example.com", "Boromir", 9), StoreError::NOT_FOUND);
    EXPECT_EQ(world.stores.batches, 0);
}

TEST_F(CharacterRepositoryTest, ASaveStoresTheCharacterAndItsBelongingsWhenGiven)
{
    const InventoryBundleRecord inventory = make_inventory(77);
    ASSERT_TRUE(
        repository.save({ FIRST_EMAIL, "aragorn" }, make_character("Aragorn", 1, 11), &inventory));
    EXPECT_EQ(world.stores.batches, 1);
    EXPECT_EQ(records().characters[FIRST_EMAIL + "/aragorn"].level, 11);
    EXPECT_EQ(records().inventories[FIRST_EMAIL + "/aragorn"].gold, 77);
    EXPECT_EQ(repository.find_player("aragorn")->level, 11);

    ASSERT_TRUE(repository.save(ARAGORN, make_character("Aragorn", 1, 12), nullptr));
    EXPECT_EQ(records().characters[FIRST_EMAIL + "/aragorn"].level, 12);
    EXPECT_EQ(records().inventories[FIRST_EMAIL + "/aragorn"].gold, 77);
    EXPECT_EQ(repository.find_player("aragorn")->level, 12);
    EXPECT_EQ(records().accounts[FIRST_EMAIL].updated_at, 100);
}

TEST_F(CharacterRepositoryTest, ASaveMustBeOfTheCharacterItNames)
{
    expect_refused(repository.save(GIMLI, make_character("Aragorn", 3, 1), nullptr),
        StoreError::INVALID_ARGUMENT);
    expect_refused(repository.save(GIMLI, make_character("Gimli", 0, 1), nullptr),
        StoreError::INVALID_ARGUMENT);
    expect_refused(
        repository.save({ SECOND_EMAIL, "aragorn" }, make_character("Aragorn", 1, 1), nullptr),
        StoreError::NOT_FOUND);
    expect_refused(
        repository.save({ FIRST_EMAIL, "nobody" }, make_character("Nobody", 9, 1), nullptr),
        StoreError::NOT_FOUND);
    EXPECT_EQ(world.stores.calls, 0);
}

TEST_F(CharacterRepositoryTest, ADelayedSaveCannotOverwriteAReplacementOrReviveADeletedCharacter)
{
    const CharacterRecord delayed = make_character("Aragorn", 1, 11);
    const InventoryBundleRecord inventory = make_inventory(77);
    ASSERT_TRUE(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    const StoreStatus save_deleted = repository.save(ARAGORN, delayed, &inventory);
    EXPECT_EQ(error_of(save_deleted), StoreError::NOT_FOUND);

    ASSERT_TRUE(repository.create_character(FIRST_EMAIL, make_bundle("Aragorn", 9), NOW));
    const StoreStatus save_replaced = repository.save(ARAGORN, delayed, &inventory);
    EXPECT_EQ(error_of(save_replaced), StoreError::CONFLICT);
    const StoreStatus bank_replaced = repository.commit_bank_transaction(
        ARAGORN, VaultStore::Side::LIGHT, { }, delayed, &inventory);
    EXPECT_EQ(error_of(bank_replaced), StoreError::CONFLICT);
    EXPECT_EQ(records().characters[FIRST_EMAIL + "/aragorn"].level, 1);
}

TEST_F(CharacterRepositoryTest, AListedCharacterTakesTheIdOfItsFirstSave)
{
    expect_refused(
        repository.save(SAM, make_character("Sam", 3, 1), nullptr), StoreError::CONFLICT);
    ASSERT_TRUE(repository.save(SAM, make_character("Sam", 4, 1), nullptr));
    EXPECT_EQ(repository.find_player("sam")->persistent_id.value(), 4u);
    const CharacterRecord changed_id = make_character("Sam", 5, 1);
    const StoreStatus conflicting_save = repository.save(SAM, changed_id, nullptr);
    EXPECT_EQ(error_of(conflicting_save), StoreError::CONFLICT);
}

TEST_F(CharacterRepositoryTest, NewEventsGoBeforeTheHistoryAlreadyStored)
{
    ASSERT_TRUE(repository.append_exploits(ARAGORN, make_history({ "newest", "newer" }).entries));
    const ExploitHistory& history = records().histories[FIRST_EMAIL + "/aragorn"];
    std::vector<std::string> events;
    events.reserve(history.entries.size());
    for (const ExploitEntry& entry : history.entries) {
        events.push_back(entry.victim_name);
    }
    EXPECT_EQ(events, (std::vector<std::string> { "newest", "newer", "late", "early" }));
    const StoreStatus empty_append = repository.append_exploits(ARAGORN, { });
    EXPECT_EQ(error_of(empty_append), StoreError::INVALID_ARGUMENT);
    const ExploitHistory newest_history = make_history({ "newest" });
    const StoreStatus wrong_owner_append
        = repository.append_exploits({ SECOND_EMAIL, "aragorn" }, newest_history.entries);
    EXPECT_EQ(error_of(wrong_owner_append), StoreError::NOT_FOUND);
}

TEST_F(CharacterRepositoryTest, ABankTransactionStoresTheVaultAndTheCharacterInOneBatch)
{
    const InventoryBundleRecord inventory = make_inventory(27);
    BankVaultRecord vault;
    vault.coins = 23;
    ASSERT_TRUE(repository.commit_bank_transaction(
        ARAGORN, VaultStore::Side::DARK, vault, make_character("Aragorn", 1, 11), &inventory));
    EXPECT_EQ(world.stores.batches, 1);
    ASSERT_EQ(records().vaults.size(), 1u);
    EXPECT_EQ(records().vaults.begin()->first,
        FIRST_EMAIL + "/" + std::to_string(static_cast<int>(VaultStore::Side::DARK)));
    EXPECT_EQ(records().vaults.begin()->second.coins, 23);
    EXPECT_EQ(records().inventories[FIRST_EMAIL + "/aragorn"].gold, 27);
    EXPECT_EQ(repository.find_player("aragorn")->level, 11);

    ASSERT_TRUE(repository.commit_bank_transaction(
        ARAGORN, VaultStore::Side::DARK, { }, make_character("Aragorn", 1, 12), nullptr));
    EXPECT_EQ(records().vaults.begin()->second.coins, 0);
    EXPECT_EQ(records().inventories[FIRST_EMAIL + "/aragorn"].gold, 27);
    EXPECT_EQ(records().characters[FIRST_EMAIL + "/aragorn"].level, 12);
}

TEST_F(CharacterRepositoryTest, EnteringTheGameMakesTheCharacterTheLastPlayedOne)
{
    ASSERT_TRUE(repository.record_last_played({ FIRST_EMAIL, "LEGOLAS" }));
    EXPECT_EQ(records().accounts[FIRST_EMAIL].last_played_character, "legolas");
    EXPECT_EQ(records().accounts[FIRST_EMAIL].updated_at, 100);
    EXPECT_EQ(world.stores.batches, 1);

    ASSERT_TRUE(repository.record_last_played(LEGOLAS));
    EXPECT_EQ(world.stores.batches, 1) << "nothing changed, so nothing is written";

    const StoreStatus wrong_owner = repository.record_last_played({ FIRST_EMAIL, "gimli" });
    EXPECT_EQ(error_of(wrong_owner), StoreError::NOT_FOUND);
    EXPECT_EQ(records().accounts[FIRST_EMAIL].last_played_character, "legolas");
}

TEST_F(CharacterRepositoryTest, ARenamedCharacterKeepsItsPlaceBelongingsAndHistory)
{
    ASSERT_TRUE(repository.rename_character(ARAGORN, "Strider", NOW));
    EXPECT_EQ(world.stores.batches, 1);
    EXPECT_EQ(to_text(records()),
        "account one@example.com updated=5000 last=strider roster=strider,legolas,sam,"
        " links=strider:strider.character.json:strider.objects.json:strider.exploits.json,"
        "legolas:legolas.character.json:legolas.objects.json:legolas.exploits.json,"
        "sam:sam.character.json:sam.objects.json:sam.exploits.json,\n"
        "account two@example.com updated=200 last= roster=gimli,"
        " links=gimli:gimli.character.json:gimli.objects.json:gimli.exploits.json,\n"
        "character one@example.com/legolas name=Legolas id=2 level=20\n"
        "character one@example.com/strider name=Strider id=1 level=10\n"
        "character two@example.com/gimli name=Gimli id=3 level=30\n"
        "inventory one@example.com/strider gold=50\n"
        "history one@example.com/strider events=late,early,\n");
    EXPECT_EQ(world.index_text(),
        "legolas one@example.com 2 20\nsam one@example.com 0 0\ngimli two@example.com 3 30\n"
        "strider one@example.com 1 10\n");
}

TEST_F(CharacterRepositoryTest, RenamingACharacterWithNothingElseSavedLeavesTheLastPlayedOneAlone)
{
    ASSERT_TRUE(repository.rename_character(LEGOLAS, "Greenleaf", NOW));
    EXPECT_EQ(records().accounts[FIRST_EMAIL].last_played_character, "aragorn");
    EXPECT_EQ(records().inventories.count(FIRST_EMAIL + "/greenleaf"), 0u);
    EXPECT_EQ(records().histories.count(FIRST_EMAIL + "/greenleaf"), 0u);
    EXPECT_EQ(repository.find_player("greenleaf")->persistent_id.value(), 2u);
}

TEST_F(CharacterRepositoryTest, ANameAnyAccountListsCannotBeTakenByARename)
{
    expect_refused(repository.rename_character(ARAGORN, "GIMLI", NOW), StoreError::ALREADY_EXISTS);
    expect_refused(
        repository.rename_character(ARAGORN, "legolas", NOW), StoreError::ALREADY_EXISTS);
    expect_refused(
        repository.rename_character(ARAGORN, "ARAGORN", NOW), StoreError::ALREADY_EXISTS);
    expect_refused(
        repository.rename_character(ARAGORN, "Two Words", NOW), StoreError::INVALID_ARGUMENT);
    expect_refused(repository.rename_character({ SECOND_EMAIL, "aragorn" }, "Strider", NOW),
        StoreError::NOT_FOUND);
    EXPECT_EQ(world.stores.calls, 0);
    expect_refused(repository.rename_character(SAM, "Samwise", NOW), StoreError::NOT_FOUND);
    EXPECT_EQ(world.stores.batches, 0);
}

TEST_F(CharacterRepositoryTest, ADeletedCharacterLeavesNoTraceOnItsAccount)
{
    ASSERT_TRUE(repository.delete_character(ARAGORN, CharacterStore::Removal::ARCHIVE, NOW));
    EXPECT_EQ(world.stores.batches, 1);
    EXPECT_EQ(to_text(records()),
        "account one@example.com updated=5000 last= roster=legolas,sam,"
        " links=legolas:legolas.character.json:legolas.objects.json:legolas.exploits.json,"
        "sam:sam.character.json:sam.objects.json:sam.exploits.json,\n"
        "account two@example.com updated=200 last= roster=gimli,"
        " links=gimli:gimli.character.json:gimli.objects.json:gimli.exploits.json,\n"
        "character one@example.com/legolas name=Legolas id=2 level=20\n"
        "character two@example.com/gimli name=Gimli id=3 level=30\n"
        "archived one@example.com/aragorn\n");
    EXPECT_EQ(repository.find_player("aragorn"), nullptr);

    // The name and the ID are free again.
    EXPECT_TRUE(repository.create_character(SECOND_EMAIL, make_bundle("Aragorn", 1), NOW));
}

TEST_F(CharacterRepositoryTest, ErasingKeepsNoCopyAndLeavesTheLastPlayedCharacterAlone)
{
    ASSERT_TRUE(repository.delete_character(LEGOLAS, CharacterStore::Removal::ERASE, NOW));
    EXPECT_TRUE(records().archived.empty());
    EXPECT_EQ(records().accounts[FIRST_EMAIL].last_played_character, "aragorn");
    const StoreStatus wrong_owner_delete = repository.delete_character(
        { SECOND_EMAIL, "aragorn" }, CharacterStore::Removal::ERASE, NOW);
    EXPECT_EQ(error_of(wrong_owner_delete), StoreError::NOT_FOUND);
    EXPECT_NE(repository.find_player("aragorn"), nullptr);
}

TEST_F(CharacterRepositoryTest, AFirstSaveAndARosterOnlyRemovalConflictInEitherOrder)
{
    MemoryStores& stores = world.stores;
    const CharacterRecord character = make_character("Sam", 4, 1);
    for (const bool save_first : { false, true }) {
        const StoreResult<std::unique_ptr<TransactionGuard>> opened = stores.begin_write();
        ASSERT_TRUE(opened);
        TransactionGuard& batch = **opened.value();
        if (save_first) {
            ASSERT_TRUE(stores.save_character(batch, FIRST_EMAIL, character));
            EXPECT_FALSE(stores.reserve_unsaved(batch, SAM));
        } else {
            ASSERT_TRUE(stores.reserve_unsaved(batch, SAM));
            EXPECT_FALSE(stores.save_character(batch, FIRST_EMAIL, character));
        }
        const StoreStatus committed = batch.commit();
        EXPECT_EQ(error_of(committed), StoreError::ABORTED);
        EXPECT_EQ(to_text(records()), records_before);
    }
}

TEST_F(CharacterRepositoryTest, ACharacterWithNothingSavedCanStillBeTakenOffTheRoster)
{
    ASSERT_TRUE(repository.delete_character(SAM, CharacterStore::Removal::ARCHIVE, NOW));
    EXPECT_EQ(records().accounts[FIRST_EMAIL].characters,
        (std::vector<std::string> { "aragorn", "legolas" }));
    EXPECT_EQ(repository.find_player("sam"), nullptr);
}

TEST_F(CharacterRepositoryTest, ACharacterWhoseRecordsDisappearedCanStillBeTakenOffTheRoster)
{
    records().characters.erase(FIRST_EMAIL + "/legolas");
    ASSERT_TRUE(repository.delete_character(LEGOLAS, CharacterStore::Removal::ARCHIVE, NOW));
    EXPECT_EQ(
        records().accounts[FIRST_EMAIL].characters, (std::vector<std::string> { "aragorn", "sam" }));
    EXPECT_EQ(repository.find_player("legolas"), nullptr);

    // Aragorn's belongings and history are still there, so he stays listed.
    records().characters.erase(FIRST_EMAIL + "/aragorn");
    records_before = to_text(records());
    index_before = world.index_text();
    expect_refused(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW),
        StoreError::CONFLICT);
}

TEST_F(CharacterRepositoryTest, BelongingsWithoutACharacterAreNotSilentlyLeftBehind)
{
    records().inventories[FIRST_EMAIL + "/sam"] = make_inventory(1);
    records_before = to_text(records());
    expect_refused(repository.delete_character(SAM, CharacterStore::Removal::ERASE, NOW),
        StoreError::CONFLICT);
}

// Fails each store call in turn, including the check for an unsaved character.
TEST(CharacterRepositoryFailures, AChangeThatFailsAtAnyStepChangesNothing)
{
    const std::vector<Change> changes = all_changes();
    for (const Change& change : changes) {
        SCOPED_TRACE(change.name);
        World finished;
        ASSERT_TRUE(change.run(finished.repository));
        const int steps = finished.stores.calls;
        for (int step = 1; step <= steps; ++step) {
            SCOPED_TRACE(step);
            World world;
            const std::string records_before = to_text(world.stores.records);
            const std::string index_before = world.index_text();
            world.stores.failing_call = step;
            const StoreStatus result = change.run(world.repository);
            ASSERT_FALSE(result);
            EXPECT_EQ(*result.error(), StoreError::IO_FAILURE);
            EXPECT_EQ(to_text(world.stores.records), records_before);
            EXPECT_EQ(world.index_text(), index_before);

            // The failure was passing, so the same change now works.
            EXPECT_TRUE(change.run(world.repository));
            EXPECT_EQ(to_text(world.stores.records), to_text(finished.stores.records));
        }
        EXPECT_GE(steps, 3);
    }
}

TEST(CharacterRepositoryFailures, AChangeStoredWithoutCleanupIsIndexedAndReported)
{
    const std::vector<Change> changes = all_changes();
    for (const Change& change : changes) {
        SCOPED_TRACE(change.name);
        World finished;
        ASSERT_TRUE(change.run(finished.repository));
        World world;
        const std::string index_before = world.index_text();
        MemoryStores& stores = world.stores;
        CharacterRepository second(
            { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
        ASSERT_TRUE(second.rebuild_index());
        stores.commit_failure = StoreError::COMMITTED_CLEANUP_FAILED;
        const StoreStatus cleanup_failed = change.run(world.repository);
        EXPECT_EQ(error_of(cleanup_failed), StoreError::COMMITTED_CLEANUP_FAILED);
        EXPECT_EQ(second.index_current(), world.index_text() == index_before);
        EXPECT_TRUE(world.repository.index_current());
        EXPECT_EQ(to_text(world.stores.records), to_text(finished.stores.records));
        EXPECT_EQ(world.index_text(), finished.index_text());

        world.stores.commit_failure.reset();
        EXPECT_TRUE(world.repository.append_exploits(GIMLI, make_history({ "later" }).entries))
            << "a change to other files goes ahead";
    }
}

TEST(CharacterRepositoryFailures, ACommitThatStopsHalfwayBlocksEveryChangeUntilTheIndexIsRebuilt)
{
    const std::vector<Change> changes = all_changes();
    for (const Change& stopped : changes) {
        SCOPED_TRACE(stopped.name);
        World world;
        const std::string index_before = world.index_text();
        MemoryStores& stores = world.stores;
        CharacterRepository second(
            { stores, stores, stores, stores, stores }, world.prototypes, world.messages);
        ASSERT_TRUE(second.rebuild_index());
        world.stores.commit_failure = StoreError::RECOVERY_REQUIRED;
        const StoreStatus stopped_result = stopped.run(world.repository);
        EXPECT_EQ(error_of(stopped_result), StoreError::RECOVERY_REQUIRED);
        EXPECT_EQ(world.index_text(), index_before);
        EXPECT_EQ(world.messages.text,
            "character change stored halfway, refusing changes until the index is rebuilt\n");

        world.stores.commit_failure.reset();
        world.stores.calls = 0;
        for (const Change& change : changes) {
            const StoreStatus primary_blocked = change.run(world.repository);
            EXPECT_EQ(error_of(primary_blocked), StoreError::RECOVERY_REQUIRED);
            const StoreStatus secondary_blocked = change.run(second);
            EXPECT_EQ(error_of(secondary_blocked), StoreError::RECOVERY_REQUIRED);
        }
        EXPECT_EQ(world.stores.calls, 0);
        EXPECT_TRUE(world.repository.load_for_login(ARAGORN)) << "reading still works";

        world.stores.calls = 0;
        world.stores.failing_call = 1;
        EXPECT_FALSE(world.repository.rebuild_index());
        const StoreStatus still_blocked = stopped.run(world.repository);
        EXPECT_EQ(error_of(still_blocked), StoreError::RECOVERY_REQUIRED);

        EXPECT_TRUE(world.repository.rebuild_index());
        EXPECT_TRUE(stopped.run(world.repository));
    }
}

TEST(CharacterRepositoryFailures, OtherCommitFailuresDoNotBlockLaterChanges)
{
    for (const StoreError reason : { StoreError::IO_FAILURE, StoreError::CONFLICT,
             StoreError::NOT_FOUND, StoreError::ALREADY_EXISTS, StoreError::CLEANUP_FAILED }) {
        World world;
        world.stores.commit_failure = reason;
        const StoreStatus failed = world.repository.record_last_played(LEGOLAS);
        EXPECT_EQ(error_of(failed), reason);
        world.stores.commit_failure.reset();
        EXPECT_TRUE(world.repository.record_last_played(LEGOLAS));
        EXPECT_EQ(world.messages.text, "");
    }
}

TEST(CharacterRepositoryFailures, DirectoryUpdateFailureAfterCommitMarksIndexStale)
{
    // Wraps a TransactionGuard to invoke a test callback right after commit publishes.
    class HookedGuard final : public TransactionGuard {
    public:
        // Wraps an engaged, non-null opened_guard and invokes callback (which must outlive this
        // guard) once after a published commit.
        HookedGuard(StoreResult<std::unique_ptr<TransactionGuard>> opened_guard,
            std::function<void()>& callback)
            : inner(std::move(opened_guard))
            , on_publish(callback)
        {
        }

        // Forwards abort to the wrapped guard.
        void abort() noexcept override
        {
            TransactionGuard& underlying = **inner.value();
            underlying.abort();
        }

        // Commits the wrapped guard and fires on_publish once when published.
        StoreStatus commit() override
        {
            TransactionGuard& underlying = **inner.value();
            const StoreStatus result = underlying.commit();
            const bool is_published = published(result);
            if (is_published && on_publish) {
                const std::function<void()> callback = std::move(on_publish);
                on_publish = nullptr;
                callback();
            }

            return result;
        }

    private:
        StoreResult<std::unique_ptr<TransactionGuard>> inner; // Owns the underlying batch guard.
        std::function<void()>& on_publish; // One-shot callback fired right after publish.
    };

    // Delegates batches to a TransactionCoordinator while firing a one-shot hook after publish.
    class HookedCoordinator final : public TransactionCoordinator {
    public:
        // Binds this coordinator to target_coordinator.
        explicit HookedCoordinator(TransactionCoordinator& target_coordinator)
            : underlying_coordinator(target_coordinator)
        {
        }

        // Opens a hooked batch over underlying_coordinator.
        StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
        {
            using Opened = StoreResult<std::unique_ptr<TransactionGuard>>;
            Opened inner = underlying_coordinator.begin_write();
            if (!inner) {
                return inner;
            }

            std::unique_ptr<TransactionGuard> guard
                = std::make_unique<HookedGuard>(std::move(inner), on_publish);
            return Opened::success(std::move(guard));
        }

        std::function<void()> on_publish; // Invoked once right after a batch publishes.

    private:
        TransactionCoordinator& underlying_coordinator; // Coordinator that opens and publishes batches.
    };

    World seed;
    MemoryStores& stores = seed.stores;
    HookedCoordinator coordinator(stores);
    MessageLog messages;
    CharacterRepository repository(
        { stores, stores, stores, stores, coordinator }, seed.prototypes, messages);
    ASSERT_TRUE(repository.rebuild_index());
    ASSERT_TRUE(repository.index_current());

    // Rebuilding right after publish removes Aragorn before the post-publish directory update runs.
    coordinator.on_publish = [&repository]() -> void {
        const StoreStatus rebuilt = repository.rebuild_index();
        EXPECT_TRUE(rebuilt);
    };

    const StoreStatus deleted
        = repository.delete_character(ARAGORN, CharacterStore::Removal::ARCHIVE, NOW);
    ASSERT_TRUE(deleted);
    ASSERT_EQ(messages.severities.size(), 1u);
    EXPECT_EQ(messages.severities.front(), rots::diagnostic_log::Severity::ERROR);
    EXPECT_EQ(messages.text.find("Aragorn"), std::string::npos);
    EXPECT_EQ(messages.text.find("aragorn"), std::string::npos);
    EXPECT_FALSE(repository.index_current());

    const StoreStatus stale_write = repository.record_last_played(LEGOLAS);
    EXPECT_EQ(error_of(stale_write), StoreError::INDEX_STALE);

    ASSERT_TRUE(repository.rebuild_index());
    EXPECT_TRUE(repository.index_current());
    EXPECT_TRUE(repository.record_last_played(LEGOLAS));
}

// Returns one line with everything a problem says.
std::string to_line(const ScanProblem& problem)
{
    return "kind " + std::to_string(static_cast<int>(problem.kind)) + " at '" + problem.location
        + "' folder '" + problem.folder_email + "' record '" + problem.record_email + "' name '"
        + problem.account_name + "' character '" + problem.character + "'";
}

// Returns the problems as text, sorted because no order is promised.
std::vector<std::string> to_lines(const std::vector<ScanProblem>& problems)
{
    std::vector<std::string> lines;
    lines.reserve(problems.size());
    for (const ScanProblem& problem : problems) {
        lines.push_back(to_line(problem));
    }
    std::sort(lines.begin(), lines.end());
    return lines;
}

const std::string THIRD_EMAIL = "three@example.com";

// Returns a problem with a character of the first account, as the store reports it.
ScanProblem first_account_problem(ScanProblem::Kind kind, const std::string& character)
{
    return { kind, "accounts/K-O/one@example.com", FIRST_EMAIL, FIRST_EMAIL, "first", character };
}

// Returns a problem the repository finds itself: it knows no path.
ScanProblem shared_problem(ScanProblem::Kind kind, const std::string& email,
    const std::string& account_name, const std::string& character)
{
    return { kind, "", email, email, account_name, character };
}

// Runs a repository over records that scans find something wrong with.
class SetAsideTest : public CharacterRepositoryTest {
protected:
    // Rebuilds the index over what the test changed, and takes the new state as the start.
    void rebuild()
    {
        EXPECT_EQ(error_of(repository.rebuild_index()), std::nullopt);
        EXPECT_TRUE(repository.index_current());
        records_before = to_text(records());
        index_before = world.index_text();
        world.stores.batches = 0;
    }

    // Lists a character on an account and saves it, unless number is 0.
    void add_character(const std::string& email, const std::string& name, std::uint64_t number)
    {
        add_to_roster(records().accounts[email], name);
        if (number != 0) {
            records().characters[email + "/" + name] = make_character(name, number, 40);
        }
    }

    // Opens a third account, which lists nothing yet.
    void add_third_account()
    {
        AccountRecord& third = records().accounts[THIRD_EMAIL];
        third.account_name = "third";
        third.normalized_email = THIRD_EMAIL;
    }

    // Returns the level the index holds for name, or -1 when it does not know the name.
    int indexed_level(const std::string& name) const
    {
        const PlayerDirectory::Entry* const entry = repository.find_player(name);
        if (entry == nullptr) {
            return -1;
        }
        return entry->level;
    }

    std::optional<StoreError> login_error(CharacterKey key) const
    {
        return error_of(repository.load_for_login(key));
    }

    StoreStatus create(const std::string& email, const std::string& name, std::uint64_t number)
    {
        return repository.create_character(email, make_bundle(name, number), NOW);
    }

    // Expects the changes that a player or staff can make to key to succeed, ending with its
    // deletion. Its number must be the one it was saved with.
    void expect_full_use(CharacterKey key, std::uint64_t number)
    {
        SCOPED_TRACE(key.name);
        const std::string name(key.name);
        const InventoryBundleRecord inventory = make_inventory(77);
        EXPECT_EQ(login_error(key), std::nullopt);
        EXPECT_EQ(error_of(repository.save(key, make_character(name, number, 41), &inventory)),
            std::nullopt);
        EXPECT_EQ(error_of(repository.append_exploits(key, make_history({ "newest" }).entries)),
            std::nullopt);
        EXPECT_EQ(error_of(repository.commit_bank_transaction(key, VaultStore::Side::LIGHT, { },
                      make_character(name, number, 42), &inventory)),
            std::nullopt);
        EXPECT_EQ(error_of(repository.record_last_played(key)), std::nullopt);
        const PlayerDirectory::Entry* const entry = repository.find_player(name);
        ASSERT_NE(entry, nullptr);
        EXPECT_EQ(entry->level, 42);
        EXPECT_EQ(entry->owner_email, key.owner_email);
        const CharacterKey renamed { key.owner_email, "Renamed" };
        EXPECT_EQ(error_of(repository.rename_character(key, renamed.name, NOW)), std::nullopt);
        EXPECT_EQ(login_error(renamed), std::nullopt);
        EXPECT_EQ(login_error(key), StoreError::NOT_FOUND);
        EXPECT_EQ(
            error_of(repository.delete_character(renamed, CharacterStore::Removal::ERASE, NOW)),
            std::nullopt);
        EXPECT_EQ(repository.find_player(renamed.name), nullptr);
        EXPECT_TRUE(repository.index_current());
    }

    // Expects every change to key, and signing in with it, to be refused with error.
    void expect_no_use(CharacterKey key, std::uint64_t number, StoreError error)
    {
        SCOPED_TRACE(std::string(key.owner_email) + " " + std::string(key.name));
        const std::string name(key.name);
        const InventoryBundleRecord inventory = make_inventory(77);
        const CharacterRecord character = make_character(name, number, 41);
        expect_refused(repository.save(key, character, &inventory), error);
        expect_refused(
            repository.append_exploits(key, make_history({ "newest" }).entries), error);
        expect_refused(repository.commit_bank_transaction(
                           key, VaultStore::Side::LIGHT, { }, character, &inventory),
            error);
        expect_refused(repository.record_last_played(key), error);
        expect_refused(repository.rename_character(key, "Renamed", NOW), error);
        for (const CharacterStore::Removal removal :
            { CharacterStore::Removal::ARCHIVE, CharacterStore::Removal::ERASE }) {
            expect_refused(repository.delete_character(key, removal, NOW), error);
        }
        EXPECT_EQ(login_error(key), error);
        EXPECT_EQ(world.stores.batches, 0) << "no batch may open";
    }
};

TEST_F(SetAsideTest, ARebuildSucceedsAndKeepsWhateverProblemsTheScansReport)
{
    EXPECT_TRUE(repository.problems().empty());
    EXPECT_EQ(world.messages.text, "") << "nothing is wrong, so nothing is logged";
    std::vector<ScanProblem>& of_accounts = world.stores.account_problems;
    std::vector<ScanProblem>& of_characters = world.stores.character_problems;
    of_accounts = { { ScanProblem::Kind::DAMAGED_ACCOUNT, "accounts/K-O/secret@example.com",
                        "secret@example.com", "", "", "" },
        { ScanProblem::Kind::MISPLACED_ACCOUNT, "accounts/old/secret@example.com",
            "secret@example.com", "hidden@example.com", "covert", "" } };
    of_characters = { first_account_problem(ScanProblem::Kind::UNLISTED_CHARACTER, "frodo") };
    rebuild();

    std::vector<ScanProblem> expected = of_accounts;
    expected.insert(expected.end(), of_characters.begin(), of_characters.end());
    EXPECT_EQ(to_lines(repository.problems()), to_lines(expected));
    ASSERT_EQ(world.messages.severities.size(), 1u) << world.messages.text;
    EXPECT_EQ(world.messages.severities.front(), rots::diagnostic_log::Severity::WARNING);
    EXPECT_NE(world.messages.text.find('3'), std::string::npos) << world.messages.text;
    for (const std::string secret : { "secret", "hidden", "covert", "frodo", "example", "accounts/" }) {
        EXPECT_EQ(world.messages.text.find(secret), std::string::npos) << world.messages.text;
    }
    EXPECT_EQ(world.stores.batches, 0) << "a rebuild writes nothing";
    expect_full_use(ARAGORN, 1);
}

TEST_F(SetAsideTest, TheProblemsAreThoseOfTheLastSuccessfulRebuild)
{
    CharacterRepository unindexed({ world.stores, world.stores, world.stores, world.stores, world.stores },
        world.prototypes, world.messages);
    world.stores.character_problems
        = { first_account_problem(ScanProblem::Kind::DAMAGED_CHARACTER, "frodo") };
    EXPECT_TRUE(unindexed.problems().empty());
    rebuild();
    const std::vector<std::string> found = to_lines(repository.problems());
    ASSERT_EQ(found.size(), 1u);

    world.stores.character_problems.clear();
    for (const int failing_call : { 1, 2 }) {
        world.stores.calls = 0;
        world.stores.failing_call = failing_call;
        EXPECT_FALSE(repository.rebuild_index());
        EXPECT_EQ(to_lines(repository.problems()), found) << failing_call;
    }
    world.stores.failing_call = 0;
    records().characters[SECOND_EMAIL + "/stranger"] = make_character("Stranger", 9, 1);
    EXPECT_EQ(error_of(repository.rebuild_index()), StoreError::CORRUPT_DATA);
    EXPECT_EQ(to_lines(repository.problems()), found) << "the store's own fault";
    records().characters.erase(SECOND_EMAIL + "/stranger");

    world.messages.text.clear();
    rebuild();
    EXPECT_TRUE(repository.problems().empty());
    EXPECT_EQ(world.messages.text, "");
}

TEST_F(SetAsideTest, AReservedNameIsRefusedUntilARebuildNoLongerFindsIt)
{
    world.stores.taken_names = { "boromir" };
    rebuild();
    for (const std::string name : { "boromir", "Boromir", "BOROMIR" }) {
        EXPECT_TRUE(repository.name_taken(name));
        expect_refused(create(SECOND_EMAIL, name, 9), StoreError::ALREADY_EXISTS);
        expect_refused(
            repository.rename_character(ARAGORN, name, NOW), StoreError::ALREADY_EXISTS);
    }
    EXPECT_EQ(repository.find_player("boromir"), nullptr);
    EXPECT_EQ(login_error({ SECOND_EMAIL, "boromir" }), StoreError::NOT_FOUND);

    world.stores.taken_names.clear();
    EXPECT_TRUE(repository.name_taken("boromir")) << "a repair needs a rebuild";
    world.stores.calls = 0;
    world.stores.failing_call = 1;
    EXPECT_FALSE(repository.rebuild_index());
    world.stores.failing_call = 0;
    EXPECT_TRUE(repository.name_taken("boromir")) << "a failed rebuild frees nothing";
    rebuild();
    EXPECT_FALSE(repository.name_taken("boromir"));
    EXPECT_EQ(error_of(create(SECOND_EMAIL, "Boromir", 9)), std::nullopt);
}

TEST_F(SetAsideTest, AnAccountThatListsAReservedNameHasFullUseOfIt)
{
    world.stores.taken_names = { "aragorn", "sam", "legolas" };
    rebuild();
    EXPECT_NE(repository.find_player("aragorn"), nullptr);
    EXPECT_EQ(error_of(repository.save(SAM, make_character("Sam", 4, 1), nullptr)), std::nullopt);
    expect_full_use(SAM, 4);
    expect_full_use(LEGOLAS, 2);

    // Renamed or deleted, a character leaves its reserved name behind.
    for (const std::string name : { "sam", "Legolas" }) {
        EXPECT_TRUE(repository.name_taken(name)) << name;
        EXPECT_EQ(repository.find_player(name), nullptr) << name;
        EXPECT_EQ(error_of(create(FIRST_EMAIL, name, 19)), StoreError::ALREADY_EXISTS) << name;
        EXPECT_EQ(error_of(repository.rename_character(GIMLI, name, NOW)),
            StoreError::ALREADY_EXISTS)
            << name;
    }
    ASSERT_TRUE(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    EXPECT_TRUE(repository.name_taken("aragorn"));
    EXPECT_EQ(error_of(create(FIRST_EMAIL, "Aragorn", 19)), StoreError::ALREADY_EXISTS);

    world.stores.taken_names.clear();
    rebuild();
    EXPECT_EQ(error_of(create(FIRST_EMAIL, "Aragorn", 19)), std::nullopt);
    EXPECT_EQ(error_of(create(SECOND_EMAIL, "Legolas", 20)), std::nullopt);
}

TEST_F(SetAsideTest, ANameIsTakenWhileAnAccountListsIt)
{
    CharacterRepository unindexed({ world.stores, world.stores, world.stores, world.stores, world.stores },
        world.prototypes, world.messages);
    EXPECT_FALSE(unindexed.name_taken("aragorn")) << "nothing is known before the first rebuild";
    for (const std::string name : { "aragorn", "ARAGORN", "Sam", "gimli" }) {
        EXPECT_TRUE(repository.name_taken(name)) << name;
    }
    EXPECT_FALSE(repository.name_taken("boromir"));
    EXPECT_FALSE(repository.name_taken(""));

    ASSERT_TRUE(create(SECOND_EMAIL, "Boromir", 9));
    EXPECT_TRUE(repository.name_taken("boromir"));
    ASSERT_TRUE(repository.rename_character(ARAGORN, "Strider", NOW));
    EXPECT_FALSE(repository.name_taken("aragorn"));
    EXPECT_TRUE(repository.name_taken("strider"));
    ASSERT_TRUE(repository.delete_character(LEGOLAS, CharacterStore::Removal::ERASE, NOW));
    EXPECT_FALSE(repository.name_taken("legolas"));
}

TEST_F(SetAsideTest, ASharedNameIsRefusedOnEveryAccountThatListsIt)
{
    add_third_account();
    add_character(SECOND_EMAIL, "aragorn", 8);
    rebuild();
    EXPECT_EQ(to_lines(repository.problems()),
        to_lines({ shared_problem(ScanProblem::Kind::SHARED_CHARACTER_NAME, FIRST_EMAIL, "first", "aragorn"),
            shared_problem(
                ScanProblem::Kind::SHARED_CHARACTER_NAME, SECOND_EMAIL, "second", "aragorn") }));
    ASSERT_EQ(world.messages.severities.size(), 1u);
    EXPECT_EQ(world.messages.severities.front(), rots::diagnostic_log::Severity::WARNING);
    EXPECT_NE(world.messages.text.find('2'), std::string::npos) << world.messages.text;
    EXPECT_EQ(world.messages.text.find("aragorn"), std::string::npos) << world.messages.text;

    EXPECT_EQ(repository.find_player("aragorn"), nullptr);
    EXPECT_TRUE(repository.name_taken("Aragorn"));
    expect_no_use(ARAGORN, 1, StoreError::CONFLICT);
    expect_no_use({ FIRST_EMAIL, "ARAGORN" }, 1, StoreError::CONFLICT);
    expect_no_use({ SECOND_EMAIL, "aragorn" }, 8, StoreError::CONFLICT);
    expect_no_use({ THIRD_EMAIL, "aragorn" }, 1, StoreError::NOT_FOUND);
    expect_refused(create(THIRD_EMAIL, "Aragorn", 9), StoreError::ALREADY_EXISTS);
    expect_refused(repository.rename_character(GIMLI, "Aragorn", NOW), StoreError::ALREADY_EXISTS);
    expect_refused(create(THIRD_EMAIL, "Boromir", 1), StoreError::CONFLICT);
    expect_refused(create(THIRD_EMAIL, "Boromir", 8), StoreError::CONFLICT);

    for (const std::string& email : { FIRST_EMAIL, SECOND_EMAIL }) {
        const StoreResult<std::vector<RosterEntry>> roster
            = repository.roster(email, RosterSort::NAME, RosterFilter::NONE);
        ASSERT_TRUE(roster);
        EXPECT_EQ(roster.value()->front().name, "aragorn") << email;
        EXPECT_TRUE(roster.value()->front().readable) << email;
    }
    expect_full_use(LEGOLAS, 2);
    expect_full_use(GIMLI, 3);
    EXPECT_EQ(error_of(create(SECOND_EMAIL, "Boromir", 9)), std::nullopt);
}

TEST_F(SetAsideTest, ANameIsSharedWhetherOrNotAnyoneSavedIt)
{
    add_third_account();
    add_character(SECOND_EMAIL, "sam", 0);
    add_character(THIRD_EMAIL, "sam", 0);
    add_character(THIRD_EMAIL, "legolas", 0);
    rebuild();
    EXPECT_EQ(repository.problems().size(), 5u);
    for (const std::string& email : { FIRST_EMAIL, SECOND_EMAIL, THIRD_EMAIL }) {
        expect_no_use({ email, "Sam" }, 9, StoreError::CONFLICT);
    }
    expect_no_use(LEGOLAS, 2, StoreError::CONFLICT);
    expect_no_use({ THIRD_EMAIL, "Legolas" }, 9, StoreError::CONFLICT);
    expect_full_use(ARAGORN, 1);
}

TEST_F(SetAsideTest, ASharedNameIsFreeAgainAtTheRebuildAfterItsRepair)
{
    add_character(SECOND_EMAIL, "aragorn", 8);
    rebuild();
    AccountRecord& second = records().accounts[SECOND_EMAIL];
    second.characters = { "gimli" };
    second.character_links.pop_back();
    records().characters.erase(SECOND_EMAIL + "/aragorn");
    EXPECT_EQ(login_error(ARAGORN), StoreError::CONFLICT) << "a repair needs a rebuild";
    EXPECT_EQ(login_error({ SECOND_EMAIL, "aragorn" }), StoreError::NOT_FOUND);
    rebuild();
    EXPECT_TRUE(repository.problems().empty());
    expect_full_use(ARAGORN, 1);
}

TEST_F(SetAsideTest, EveryCharacterWithASharedIdCanBeUsed)
{
    add_character(SECOND_EMAIL, "boromir", 1);
    add_character(SECOND_EMAIL, "frodo", 1);
    rebuild();
    EXPECT_EQ(to_lines(repository.problems()),
        to_lines({ shared_problem(ScanProblem::Kind::SHARED_PLAYER_ID, FIRST_EMAIL, "first", "aragorn"),
            shared_problem(ScanProblem::Kind::SHARED_PLAYER_ID, SECOND_EMAIL, "second", "boromir"),
            shared_problem(ScanProblem::Kind::SHARED_PLAYER_ID, SECOND_EMAIL, "second", "frodo") }));
    ASSERT_EQ(world.messages.severities.size(), 1u);
    EXPECT_NE(world.messages.text.find('3'), std::string::npos) << world.messages.text;

    // A new level of one leaves the others as they were.
    ASSERT_TRUE(repository.save(ARAGORN, make_character("Aragorn", 1, 11), nullptr));
    EXPECT_TRUE(repository.index_current());
    EXPECT_EQ(indexed_level("aragorn"), 11);
    EXPECT_EQ(indexed_level("boromir"), 40);
    EXPECT_EQ(indexed_level("frodo"), 40);

    const auto expect_id_in_use = [this]() -> void {
        EXPECT_EQ(error_of(create(SECOND_EMAIL, "Bilbo", 1)), StoreError::CONFLICT);
        EXPECT_EQ(error_of(repository.save(SAM, make_character("Sam", 1, 1), nullptr)),
            StoreError::CONFLICT);
        EXPECT_EQ(error_of(repository.save(GIMLI, make_character("Gimli", 1, 1), nullptr)),
            StoreError::CONFLICT);
    };
    expect_id_in_use();
    expect_full_use({ SECOND_EMAIL, "boromir" }, 1);
    expect_id_in_use();
    expect_full_use(ARAGORN, 1);
    expect_id_in_use();
    EXPECT_EQ(repository.problems().size(), 3u) << "problems change only in a rebuild";
    expect_full_use({ SECOND_EMAIL, "frodo" }, 1);
    EXPECT_EQ(error_of(create(SECOND_EMAIL, "Bilbo", 1)), std::nullopt) << "the last one is gone";
}

TEST_F(SetAsideTest, ACharacterWithASharedIdKeepsIt)
{
    add_character(SECOND_EMAIL, "boromir", 1);
    rebuild();
    for (const std::uint64_t other_id : { 2, 9 }) {
        expect_refused(
            repository.save(ARAGORN, make_character("Aragorn", other_id, 11), nullptr),
            StoreError::CONFLICT);
    }
}

TEST_F(SetAsideTest, ACopiedCharacterSharesItsNameAndItsId)
{
    add_character(SECOND_EMAIL, "aragorn", 1);
    add_character(SECOND_EMAIL, "boromir", 1);
    rebuild();
    const ScanProblem::Kind shared_name = ScanProblem::Kind::SHARED_CHARACTER_NAME;
    const ScanProblem::Kind shared_id = ScanProblem::Kind::SHARED_PLAYER_ID;
    EXPECT_EQ(to_lines(repository.problems()),
        to_lines({ shared_problem(shared_name, FIRST_EMAIL, "first", "aragorn"),
            shared_problem(shared_name, SECOND_EMAIL, "second", "aragorn"),
            shared_problem(shared_id, FIRST_EMAIL, "first", "aragorn"),
            shared_problem(shared_id, SECOND_EMAIL, "second", "aragorn"),
            shared_problem(shared_id, SECOND_EMAIL, "second", "boromir") }));
    expect_no_use(ARAGORN, 1, StoreError::CONFLICT);
    expect_no_use({ SECOND_EMAIL, "aragorn" }, 1, StoreError::CONFLICT);
    expect_full_use({ SECOND_EMAIL, "boromir" }, 1);
    EXPECT_EQ(error_of(create(SECOND_EMAIL, "Bilbo", 1)), StoreError::CONFLICT)
        << "the copies still have the ID";
}

TEST_F(SetAsideTest, ADamagedCharacterHarmsOnlyItself)
{
    for (const StoreError reason : { StoreError::CORRUPT_DATA, StoreError::IO_FAILURE }) {
        SCOPED_TRACE(static_cast<int>(reason));
        World damaged_world;
        CharacterRepository& tested = damaged_world.repository;
        Records& stored = damaged_world.stores.records;
        stored.damaged[FIRST_EMAIL + "/aragorn"] = reason;
        damaged_world.stores.character_problems
            = { first_account_problem(ScanProblem::Kind::DAMAGED_CHARACTER, "aragorn") };
        ASSERT_TRUE(tested.rebuild_index());
        const std::string before = to_text(stored);

        const CharacterRecord aragorn = make_character("Aragorn", 1, 11);
        const InventoryBundleRecord inventory = make_inventory(1);
        EXPECT_EQ(error_of(tested.load_for_login(ARAGORN)), reason);
        EXPECT_EQ(error_of(tested.save(ARAGORN, aragorn, &inventory)), reason);
        EXPECT_EQ(error_of(tested.commit_bank_transaction(
                      ARAGORN, VaultStore::Side::LIGHT, { }, aragorn, &inventory)),
            reason);
        EXPECT_EQ(error_of(tested.rename_character(ARAGORN, "Strider", NOW)), reason);
        EXPECT_EQ(
            error_of(tested.delete_character(ARAGORN, CharacterStore::Removal::ARCHIVE, NOW)),
            reason);
        EXPECT_EQ(to_text(stored), before);
        EXPECT_TRUE(tested.name_taken("aragorn"));

        EXPECT_EQ(error_of(tested.load_for_login(LEGOLAS)), std::nullopt);
        EXPECT_EQ(error_of(tested.save(LEGOLAS, make_character("Legolas", 2, 21), &inventory)),
            std::nullopt);
        EXPECT_EQ(error_of(tested.save(SAM, make_character("Sam", 4, 1), nullptr)), std::nullopt);
        EXPECT_EQ(error_of(tested.create_character(FIRST_EMAIL, make_bundle("Boromir", 9), NOW)),
            std::nullopt);
        EXPECT_EQ(error_of(tested.rename_character(LEGOLAS, "Greenleaf", NOW)), std::nullopt);
        EXPECT_EQ(error_of(tested.delete_character(SAM, CharacterStore::Removal::ERASE, NOW)),
            std::nullopt);

        const StoreStatus erased
            = tested.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW);
        if (reason == StoreError::CORRUPT_DATA) {
            EXPECT_EQ(error_of(erased), std::nullopt);
            EXPECT_EQ(error_of(tested.create_character(FIRST_EMAIL, make_bundle("Aragorn", 10), NOW)),
                std::nullopt);
        } else {
            EXPECT_EQ(error_of(erased), reason);
        }
        EXPECT_TRUE(tested.index_current());
    }
}

// Each check of a login is made to fail together with later ones.
class LoginOrderTest : public SetAsideTest {
protected:
    // A second repository over the same stores.
    CharacterRepository other { { world.stores, world.stores, world.stores, world.stores, world.stores },
        world.prototypes, world.messages };
};

TEST_F(LoginOrderTest, NobodySignsInBeforeTheFirstIndex)
{
    EXPECT_EQ(error_of(other.load_for_login(ARAGORN)), StoreError::INDEX_STALE);
    EXPECT_EQ(error_of(other.load_for_login({ "nobody@example.com", "aragorn" })), StoreError::INDEX_STALE);
    world.stores.calls = 0;
    world.stores.failing_call = 1;
    EXPECT_FALSE(other.rebuild_index());
    EXPECT_EQ(error_of(other.load_for_login(ARAGORN)), StoreError::INDEX_STALE)
        << "a failed rebuild is not a first one";
    world.stores.calls = 0;
    EXPECT_EQ(error_of(other.load_for_login(ARAGORN)), StoreError::INDEX_STALE)
        << "the index comes before the account, which cannot be read";
    world.stores.failing_call = 0;
    ASSERT_TRUE(other.rebuild_index());
    EXPECT_EQ(error_of(other.load_for_login(ARAGORN)), std::nullopt);
}

TEST_F(LoginOrderTest, TheAccountsOwnFailureComesBeforeASharedName)
{
    add_character(SECOND_EMAIL, "aragorn", 8);
    rebuild();
    world.stores.calls = 0;
    world.stores.failing_call = 1;
    EXPECT_EQ(login_error(ARAGORN), StoreError::IO_FAILURE);
    world.stores.failing_call = 0;
    EXPECT_EQ(login_error({ "nobody@example.com", "aragorn" }), StoreError::NOT_FOUND);
    records().accounts[FIRST_EMAIL].characters = { "legolas" };
    EXPECT_EQ(login_error(ARAGORN), StoreError::NOT_FOUND) << "no longer listed";
    EXPECT_EQ(login_error({ SECOND_EMAIL, "aragorn" }), StoreError::CONFLICT);
}

TEST_F(LoginOrderTest, ASharedNameComesBeforeAnUnfinishedWriteAndDamage)
{
    add_character(SECOND_EMAIL, "aragorn", 8);
    rebuild();
    world.stores.unwritable[FIRST_EMAIL + "/aragorn"] = StoreError::RECOVERY_REQUIRED;
    records().damaged[FIRST_EMAIL + "/aragorn"] = StoreError::CORRUPT_DATA;
    EXPECT_EQ(login_error(ARAGORN), StoreError::CONFLICT);
}

TEST_F(LoginOrderTest, ACharacterTheIndexGivesToNobodyOrToAnotherComesBeforeDamage)
{
    ASSERT_TRUE(other.rebuild_index());
    ASSERT_TRUE(other.create_character(SECOND_EMAIL, make_bundle("Boromir", 9), NOW));
    const CharacterKey boromir { SECOND_EMAIL, "Boromir" };
    EXPECT_EQ(login_error(boromir), StoreError::INDEX_STALE);
    records().damaged[SECOND_EMAIL + "/boromir"] = StoreError::CORRUPT_DATA;
    world.stores.unwritable[SECOND_EMAIL + "/boromir"] = StoreError::RECOVERY_REQUIRED;
    EXPECT_EQ(login_error(boromir), StoreError::INDEX_STALE);
    records().damaged.clear();
    world.stores.unwritable.clear();

    // The same name and ID on another account.
    ASSERT_TRUE(other.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    ASSERT_TRUE(other.create_character(SECOND_EMAIL, make_bundle("Aragorn", 1), NOW));
    EXPECT_EQ(login_error(ARAGORN), StoreError::NOT_FOUND);
    EXPECT_EQ(login_error({ SECOND_EMAIL, "aragorn" }), StoreError::INDEX_STALE);
    ASSERT_TRUE(repository.rebuild_index());
    EXPECT_EQ(login_error({ SECOND_EMAIL, "aragorn" }), std::nullopt);
    EXPECT_EQ(login_error(boromir), std::nullopt);
}

TEST_F(LoginOrderTest, ACharacterThatCannotBeSavedNowIsRefusedBeforeItsDamageIsSeen)
{
    // The index was built before anything went wrong, and is not rebuilt.
    std::map<std::string, StoreError, std::less<>>& unwritable = world.stores.unwritable;
    for (const StoreError reason :
        { StoreError::RECOVERY_REQUIRED, StoreError::IO_FAILURE, StoreError::CORRUPT_DATA }) {
        unwritable[FIRST_EMAIL + "/aragorn"] = reason;
        EXPECT_EQ(login_error(ARAGORN), reason) << "the store's own error";
        EXPECT_EQ(login_error({ FIRST_EMAIL, "ARAGORN" }), reason);
    }
    unwritable[FIRST_EMAIL + "/aragorn"] = StoreError::RECOVERY_REQUIRED;
    records().damaged[FIRST_EMAIL + "/aragorn"] = StoreError::CORRUPT_DATA;
    EXPECT_EQ(login_error(ARAGORN), StoreError::RECOVERY_REQUIRED);
    records().damaged.clear();
    records().characters[FIRST_EMAIL + "/aragorn"].persistent_id = PersistentId { 9u };
    EXPECT_EQ(login_error(ARAGORN), StoreError::RECOVERY_REQUIRED) << "before the ID is compared";
    records().characters[FIRST_EMAIL + "/aragorn"].persistent_id = PersistentId { 1u };

    EXPECT_EQ(login_error(LEGOLAS), std::nullopt) << "only that character waits";
    EXPECT_EQ(login_error(GIMLI), std::nullopt);
    EXPECT_NE(repository.find_player("aragorn"), nullptr);
    EXPECT_EQ(world.stores.batches, 0);

    unwritable.clear();
    EXPECT_EQ(login_error(ARAGORN), std::nullopt) << "once staff cleared the files";
}

TEST_F(LoginOrderTest, AReportOfTheLastRebuildDoesNotRefuseALogin)
{
    // The files decide. These can be repaired, or beside a file that no save writes.
    world.stores.account_problems
        = { first_account_problem(ScanProblem::Kind::UNFINISHED_WRITE, "") };
    world.stores.character_problems
        = { first_account_problem(ScanProblem::Kind::UNFINISHED_WRITE, "aragorn"),
              first_account_problem(ScanProblem::Kind::UNLISTED_CHARACTER, "frodo") };
    rebuild();
    EXPECT_EQ(login_error(ARAGORN), std::nullopt);
    EXPECT_EQ(login_error(LEGOLAS), std::nullopt);
}

TEST_F(LoginOrderTest, ACharacterWithAnotherIdThanTheIndexHoldsIsRefused)
{
    ASSERT_TRUE(other.rebuild_index());
    ASSERT_TRUE(other.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    ASSERT_TRUE(other.create_character(FIRST_EMAIL, make_bundle("Aragorn", 9), NOW));
    EXPECT_EQ(login_error(ARAGORN), StoreError::INDEX_STALE) << "not the character it indexed";
    ASSERT_TRUE(repository.rebuild_index());
    EXPECT_EQ(login_error(ARAGORN), std::nullopt);
}

TEST_F(LoginOrderTest, ACharacterIndexedWithoutAnIdMayHaveAnyUnusedOne)
{
    ASSERT_TRUE(other.rebuild_index());
    ASSERT_TRUE(other.save(SAM, make_character("Sam", 4, 1), nullptr));
    EXPECT_FALSE(repository.index_current());
    EXPECT_EQ(login_error(SAM), std::nullopt);

    records().characters[FIRST_EMAIL + "/sam"].persistent_id = PersistentId { 2u };
    EXPECT_EQ(login_error(SAM), StoreError::INDEX_STALE) << "Legolas has that ID";
}

TEST_F(LoginOrderTest, AStaleIndexThatStillAgreesWithTheFilesRefusesNobody)
{
    ASSERT_TRUE(other.rebuild_index());
    ASSERT_TRUE(other.save(ARAGORN, make_character("Aragorn", 1, 11), nullptr));
    ASSERT_TRUE(other.rename_character(LEGOLAS, "Greenleaf", NOW));
    EXPECT_FALSE(repository.index_current());
    const StoreResult<PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_EQ(player.value()->character.level, 11);
    EXPECT_EQ(login_error(GIMLI), std::nullopt);
    EXPECT_EQ(login_error(LEGOLAS), StoreError::NOT_FOUND);
    EXPECT_EQ(login_error({ FIRST_EMAIL, "greenleaf" }), StoreError::INDEX_STALE);

    world.stores.calls = 0;
    world.stores.failing_call = 1;
    EXPECT_FALSE(repository.rebuild_index());
    world.stores.failing_call = 0;
    EXPECT_EQ(login_error(ARAGORN), std::nullopt) << "after a failed rebuild";
}

TEST_F(LoginOrderTest, ThisRepositorysOwnChangesCanBePlayedAtOnce)
{
    const CharacterKey boromir { SECOND_EMAIL, "Boromir" };
    ASSERT_TRUE(create(SECOND_EMAIL, "Boromir", 9));
    EXPECT_EQ(login_error(boromir), std::nullopt);
    ASSERT_TRUE(repository.save(SAM, make_character("Sam", 4, 1), nullptr));
    EXPECT_EQ(login_error(SAM), std::nullopt);
    ASSERT_TRUE(repository.rename_character(ARAGORN, "Strider", NOW));
    EXPECT_EQ(login_error({ FIRST_EMAIL, "Strider" }), std::nullopt);
    EXPECT_EQ(login_error(ARAGORN), StoreError::NOT_FOUND);
    ASSERT_TRUE(repository.delete_character(boromir, CharacterStore::Removal::ERASE, NOW));
    EXPECT_EQ(login_error(boromir), StoreError::NOT_FOUND);
    ASSERT_TRUE(create(SECOND_EMAIL, "Boromir", 10));
    EXPECT_EQ(login_error(boromir), std::nullopt) << "with a new ID";
}

} // namespace
