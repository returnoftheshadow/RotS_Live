// Runs the same character changes through the server's own functions and through
// rots::character_repository::CharacterRepository, each on its own files, and compares what is
// stored.

#include "../account_management.h"
#include "../character_json.h"
#include "../exploits_json.h"
#include "../mob_progs/banker.h"
#include "../objects_json.h"
#include "../roster_cache.h"
#include "../utils.h"
#include "rots/character_repository/character_repository.h"
#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/player_files.h"
#include "rots/storage_fs/player_migration.h"
#include "scoped_global.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

extern index_data* obj_index;
extern obj_data* obj_proto;
extern int top_of_objt;

namespace {

namespace codec = rots::persistence_codec;
namespace dto = rots::persistence_dto;
namespace repo = rots::character_repository;
namespace roster_order = rots::roster_order;
namespace storage = rots::storage_fs;
using rots::domain_ids::MobVnum;
using rots::domain_ids::ObjVnum;
using rots::domain_ids::PersistentId;
using rots::domain_ids::RoomRnum;
using rots::domain_ids::RoomVnum;
using rots::storage_ports::CharacterKey;
using rots::storage_ports::CharacterStore;
using rots::storage_ports::StoreError;
using rots::storage_ports::StoreResult;
using rots::storage_ports::VaultStore;
using rots_tests::ScopedGlobal;

// The server's storage root, under the fixture's temporary working directory.
const std::string SERVER_ROOT = "server";
const std::string SCRATCH_ROOT = "scratch";
// Account "one" owns Aragorn and Legolas, "two" owns Gimli.
const std::string FIRST_EMAIL = "one@example.com";
const std::string SECOND_EMAIL = "two@example.com";
constexpr CharacterKey ARAGORN { "one@example.com", "Aragorn" };
constexpr CharacterKey LEGOLAS { "one@example.com", "Legolas" };
constexpr CharacterKey GIMLI { "two@example.com", "Gimli" };
constexpr long CREATED_AT = 1700001000;
constexpr long NOW = 1700009000;

// Keeps every message.
class MessageLog final : public rots::diagnostic_log::DiagnosticLogger {
public:
    void log(rots::diagnostic_log::Severity, std::string_view message) noexcept override
    {
        text.append(message).append("\n");
    }

    std::string text; // Messages so far, one a line.
};

// Looks objects up in the server's own prototype table.
class ServerPrototypes final : public rots::world_catalog::PrototypeCatalog {
public:
    const dto::WorldObjDef* find_object(ObjVnum number) const override
    {
        for (int index = 0; index <= top_of_objt; ++index) {
            if (obj_index[index].virt == number.value()) {
                found.number = number;
                found.type = obj_proto[index].obj_flags.type_flag;
                found.flags = obj_proto[index].obj_flags.extra_flags;
                return &found;
            }
        }
        return nullptr;
    }
    const dto::WorldMobDef* find_mobile(MobVnum) const override { return nullptr; }
    RoomRnum resolve_load_room(RoomVnum) const override { return RoomRnum { -1 }; }

private:
    mutable dto::WorldObjDef found; // The latest prototype found.
};

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input) << path;
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

void write_file(const std::filesystem::path& path, const std::string& bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << bytes;
    output.close();
    EXPECT_TRUE(output) << path;
}

// Returns every file below root with its bytes, keyed by its path with '/' separators.
std::map<std::string, std::string> read_tree(const std::string& root)
{
    std::map<std::string, std::string> tree;
    std::error_code error;
    std::filesystem::recursive_directory_iterator cursor(root, error);
    for (const std::filesystem::recursive_directory_iterator end; !error && cursor != end;
        cursor.increment(error)) {
        if (cursor->is_regular_file(error)) {
            const std::filesystem::path key = cursor->path().lexically_relative(root);
            tree[key.generic_string()] = read_file(cursor->path());
        }
    }
    EXPECT_FALSE(error) << error.message();
    return tree;
}

// Returns the paths in a tree without the files' bytes.
std::vector<std::string> paths_of(const std::map<std::string, std::string>& tree)
{
    std::vector<std::string> paths;
    for (const std::pair<const std::string, std::string>& file : tree) {
        paths.push_back(file.first);
    }
    return paths;
}

bool ends_with(const std::string& text, std::string_view ending)
{
    return text.size() >= ending.size()
        && text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
}

// Returns a stored file as the server reads it and writes it back, because the two sides lay out
// their JSON differently.
std::string as_server_reads(const std::string& path, const std::string& bytes)
{
    std::string error;
    if (ends_with(path, "account.json")) {
        account::AccountData data;
        EXPECT_TRUE(account::deserialize_account_from_json(bytes, &data, &error)) << error;
        return account::serialize_account_to_json(data);
    }

    if (ends_with(path, ".character.json")) {
        character_json::CharacterData data;
        EXPECT_TRUE(character_json::deserialize_character_from_json(bytes, &data, &error)) << error;
        return character_json::serialize_character_to_json(data);
    }

    if (ends_with(path, ".objects.json")) {
        objects_json::ObjectSaveData data;
        EXPECT_TRUE(objects_json::deserialize_objects_from_json(bytes, &data, &error)) << error;
        return objects_json::serialize_objects_to_json(data);
    }

    if (ends_with(path, ".exploits.json")) {
        exploits_json::ExploitHistoryData data;
        EXPECT_TRUE(exploits_json::deserialize_exploits_from_json(bytes, &data, &error)) << error;
        return exploits_json::serialize_exploits_to_json(data);
    }

    bank_vault vault;
    EXPECT_TRUE(deserialize_bank_vault(bytes, &vault, &error)) << path << ": " << error;
    return serialize_bank_vault(vault);
}

// Returns every account's records under root by "<email>/<file>", as the server reads them.
std::map<std::string, std::string> account_records(const std::string& root)
{
    const std::map<std::string, std::string> tree = read_tree(root);
    std::map<std::string, std::string> records;
    for (const std::pair<const std::string, std::string>& file : tree) {
        const std::string& path = file.first;
        if (path.find("accounts/") != 0) {
            continue;
        }
        const std::size_t email = path.find('/', path.find('/') + 1) + 1;
        records[path.substr(email)] = as_server_reads(path, file.second);
    }
    return records;
}

std::map<std::string, std::string> server_records() { return account_records(SERVER_ROOT); }
std::map<std::string, std::string> repository_records() { return account_records(SCRATCH_ROOT); }

char_file_u make_stored_character(const char* name, int number, int level)
{
    char_file_u character { };
    std::snprintf(character.name, sizeof(character.name), "%s", name);
    std::snprintf(character.title, sizeof(character.title), "%s", "the Ranger");
    character.sex = SEX_MALE;
    character.race = RACE_HUMAN;
    character.level = level;
    character.birth = CREATED_AT;
    character.points.gold = 1234;
    character.specials2.idnum = number;
    character.specials2.load_room = 3001;
    character.specials2.tactics = TACTICS_NORMAL;
    character.profs.prof_level[PROF_WARRIOR] = level;
    character.profs.prof_coof[PROF_WARRIOR] = 34;
    return character;
}

objects_json::ObjectSaveData make_object_save(int gold, int item_number)
{
    objects_json::ObjectSaveData data;
    data.rent.rentcode = RENT_CRASH;
    data.rent.gold = gold;
    objects_json::ObjectRecord& object = data.objects.emplace_back();
    object.item_number = item_number;
    object.wear_pos = MAX_WEAR;
    object.values = { 1, 2, 3, 4, 5 };
    data.aliases.push_back({ "k", "kill" });
    return data;
}

std::vector<exploit_record> make_exploits(const std::vector<std::string>& events)
{
    std::vector<exploit_record> records;
    for (const std::string& event : events) {
        exploit_record& record = records.emplace_back();
        record = exploit_record { };
        record.type = EXPLOIT_ACHIEVEMENT;
        std::snprintf(record.chtime, sizeof(record.chtime), "%s", "Wed Dec 16 12:00:00 2026");
        std::snprintf(record.chVictimName, sizeof(record.chVictimName), "%s", event.c_str());
    }
    return records;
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

// Creates the directory and returns its physical path.
std::filesystem::path make_directory(const std::string& name)
{
    std::error_code error;
    std::filesystem::create_directory(name, error);
    EXPECT_FALSE(error) << error.message();
    const std::filesystem::path root = std::filesystem::canonical(name, error);
    EXPECT_FALSE(error) << error.message();
    return root;
}

// Starts both sides from the same accounts: the server's own files, and their import into a
// scratch tree.
class CharacterRepositoryParity : public testing::Test {
protected:
    void SetUp() override
    {
        roster_cache::set_enabled(false);
        make_directory(SERVER_ROOT);
        for (const std::string& email : { FIRST_EMAIL, SECOND_EMAIL }) {
            ASSERT_TRUE(account::create_account_for_email(
                SERVER_ROOT, email, "ValidPass1", CREATED_AT, nullptr, &server_error))
                << server_error;
        }
        add_server_character("one", make_stored_character("Aragorn", 1, 10));
        add_server_character("one", make_stored_character("Legolas", 2, 20));
        add_server_character("two", make_stored_character("Gimli", 3, 30));
        // Legolas has nothing but his character.
        write_server_objects("one", "Aragorn", make_object_save(50, 1001));
        write_server_exploits("one", "Aragorn", { "late", "early" });
    }

    // Copies the server's files into the repository's store and opens it.
    void import()
    {
        const std::map<std::string, std::string> tree = read_tree(SERVER_ROOT);
        std::vector<storage::SnapshotFile> snapshot;
        for (const auto& [key, bytes] : tree) {
            snapshot.push_back({ key, bytes });
        }
        ASSERT_TRUE(storage::migrate_players(store, snapshot));
        ASSERT_TRUE(repository.rebuild_index());
        expect_same_records();
    }

    void write_server_character(const std::string& account_name, const char_file_u& character)
    {
        ASSERT_TRUE(account::write_account_character_file(
            SERVER_ROOT, account_name, character, &server_error))
            << server_error;
    }
    void add_server_character(
        const std::string& account_name, const char_file_u& character, long linked_at = CREATED_AT)
    {
        ASSERT_TRUE(account::admin_link_character(
            SERVER_ROOT, account_name, character.name, linked_at, nullptr, &server_error))
            << server_error;
        write_server_character(account_name, character);
    }
    void write_server_objects(const std::string& account_name, const std::string& character_name,
        const objects_json::ObjectSaveData& data)
    {
        std::string bytes;
        ASSERT_TRUE(objects_json::object_save_data_to_binary(data, &bytes, &server_error))
            << server_error;
        ASSERT_TRUE(account::write_account_object_file(
            SERVER_ROOT, account_name, character_name, bytes, &server_error))
            << server_error;
    }
    void write_server_exploits(const std::string& account_name, const std::string& character_name,
        const std::vector<std::string>& events)
    {
        ASSERT_TRUE(account::write_account_exploit_file(
            SERVER_ROOT, account_name, character_name, make_exploits(events), &server_error))
            << server_error;
    }

    static void use_server_vaults()
    {
        bank_vault_forget_all_for_tests();
        bank_set_directory_resolver([](const std::string&) -> std::string {
            return SERVER_ROOT + "/accounts/K-O/" + FIRST_EMAIL;
        });
    }
    static void forget_server_vaults()
    {
        bank_set_directory_resolver({ });
        bank_vault_forget_all_for_tests();
    }

    // Puts coins into the first account's light vault with the server's own code.
    void write_server_vault(int coins)
    {
        use_server_vaults();
        std::string error;
        bank_vault* const vault = bank_vault_open("one", BANK_SIDE_LIGHT, &error);
        ASSERT_NE(vault, nullptr) << error;
        vault->coins = coins;
        ASSERT_TRUE(bank_vault_write("one", BANK_SIDE_LIGHT, &error)) << error;
        forget_server_vaults();
    }

    // Returns the coins the server finds in the first account's light vault.
    int server_vault_coins()
    {
        use_server_vaults();
        std::string error;
        const bank_vault* const vault = bank_vault_open("one", BANK_SIDE_LIGHT, &error);
        int coins = -1;
        if (vault != nullptr) {
            coins = vault->coins;
        }
        EXPECT_NE(vault, nullptr) << error;
        forget_server_vaults();
        return coins;
    }

    // Returns the gold the server finds with a character's gear, or -1 when it cannot read it.
    int server_gold(const std::string& account_name, const std::string& character_name)
    {
        std::string bytes;
        objects_json::ObjectSaveData save;
        const bool loaded = account::read_account_object_file(
                                SERVER_ROOT, account_name, character_name, &bytes, &server_error)
            && objects_json::object_save_data_from_binary(bytes, &save, &server_error);
        EXPECT_TRUE(loaded) << server_error;
        if (!loaded) {
            return -1;
        }
        return save.rent.gold;
    }

    // Returns the bytes of one of the server's files for a character.
    std::string server_file(const std::string& email, const std::string& file)
    {
        std::string buckets = "P-T";
        if (email == FIRST_EMAIL) {
            buckets = "K-O";
        }
        return read_file(SERVER_ROOT + "/accounts/" + buckets + "/" + email + "/" + file);
    }

    // Returns what the server stores for a character, as the repository's records.
    dto::CharacterRecord server_character(const std::string& email, const std::string& name)
    {
        const codec::Result<dto::CharacterRecord> record = codec::decode_character(server_file(email, name + ".character.json"));
        if (!record) {
            ADD_FAILURE() << "The codec refused the server's file of " << name;
            return { };
        }
        return *record.value();
    }
    dto::InventoryBundleRecord server_inventory(const std::string& email, const std::string& name)
    {
        const codec::Result<dto::InventoryBundleRecord> record = codec::decode_inventory(server_file(email, name + ".objects.json"));
        if (!record) {
            ADD_FAILURE() << "The codec refused the server's file of " << name;
            return { };
        }
        return *record.value();
    }
    dto::ExploitHistory server_history(const std::string& email, const std::string& name)
    {
        const codec::Result<dto::ExploitHistory> record = codec::decode_exploits(server_file(email, name + ".exploits.json"));
        if (!record) {
            ADD_FAILURE() << "The codec refused the server's file of " << name;
            return { };
        }
        return *record.value();
    }

    // Expects every record to agree on both sides, and the repository's index to be what another
    // repository finds in the files.
    void expect_same_records()
    {
        const std::map<std::string, std::string> expected = server_records();
        ASSERT_EQ(expected.count("one@example.com/account.json"), 1u);
        EXPECT_EQ(repository_records(), expected);
        repo::CharacterRepository reopened({ files, files, files, files, store }, prototypes, log);
        ASSERT_TRUE(reopened.rebuild_index());
        for (const std::string name :
            { "aragorn", "legolas", "gimli", "strider", "greenleaf", "boromir" }) {
            SCOPED_TRACE(name);
            const repo::PlayerDirectory::Entry* const kept = repository.find_player(name);
            const repo::PlayerDirectory::Entry* const stored = reopened.find_player(name);
            ASSERT_EQ(kept == nullptr, stored == nullptr);
            if (kept != nullptr) {
                EXPECT_EQ(kept->name, stored->name);
                EXPECT_EQ(kept->owner_email, stored->owner_email);
                EXPECT_EQ(kept->persistent_id, stored->persistent_id);
                EXPECT_EQ(kept->level, stored->level);
            }
        }
    }

    std::string last_played() const
    {
        const StoreResult<dto::AccountRecord> loaded = files.load_by_email(FIRST_EMAIL);
        if (!loaded) {
            ADD_FAILURE() << "The first account cannot be read.";
            return "";
        }
        return loaded.value()->last_played_character;
    }

    // The working directory both roots are relative to. It outlives the stores below.
    rots_tests::TemporaryWorkingDirectory working_directory;
    MessageLog log; // What the repository and its store reported.
    storage::AtomicFileStore store { make_directory(SCRATCH_ROOT), log }; // The scratch files.
    storage::PlayerFiles files { store }; // Reads and writes them.
    ServerPrototypes prototypes; // The server's objects.
    // Under test.
    repo::CharacterRepository repository { { files, files, files, files, store }, prototypes, log };
    std::string server_error; // Message of the latest server call.
};

TEST_F(CharacterRepositoryParity, ANewCharacterIsStoredAsTheServerStoresIt)
{
    import();
    add_server_character("two", make_stored_character("Boromir", 9, 1), NOW);
    write_server_objects("two", "Boromir", make_object_save(0, 1001));
    write_server_exploits("two", "Boromir", { "birth" });

    const rots::storage_ports::StoreStatus created = repository.create_character(SECOND_EMAIL,
        { server_character(SECOND_EMAIL, "boromir"), server_inventory(SECOND_EMAIL, "boromir"),
            server_history(SECOND_EMAIL, "boromir") },
        NOW);
    ASSERT_TRUE(created);
    expect_same_records();
}

TEST_F(CharacterRepositoryParity, SavesEventsAndEntryAreStoredAsTheServerStoresThem)
{
    import();
    write_server_character("one", make_stored_character("Aragorn", 1, 11));
    write_server_objects("one", "Aragorn", make_object_save(77, 1002));
    const dto::InventoryBundleRecord inventory = server_inventory(FIRST_EMAIL, "aragorn");
    ASSERT_TRUE(repository.save(ARAGORN, server_character(FIRST_EMAIL, "aragorn"), &inventory));
    expect_same_records();

    write_server_exploits("one", "Aragorn", { "newest", "late", "early" });
    const dto::ExploitHistory history = server_history(FIRST_EMAIL, "aragorn");
    ASSERT_TRUE(repository.append_exploits(ARAGORN, { history.entries.front() }));
    expect_same_records();

    // The server keeps no last played character, so this leaves everything it reads alone.
    ASSERT_TRUE(repository.record_last_played(LEGOLAS));
    EXPECT_EQ(last_played(), "legolas");
    expect_same_records();
}

TEST_F(CharacterRepositoryParity, ABankDepositStoresTheSameVaultAndCharacter)
{
    import();
    bank_vault_forget_all_for_tests();
    bank_set_directory_resolver([](const std::string&) -> std::string {
        return SERVER_ROOT + "/accounts/K-O/" + FIRST_EMAIL;
    });
    std::string error;
    bank_vault* const vault = bank_vault_open("one", BANK_SIDE_LIGHT, &error);
    ASSERT_NE(vault, nullptr) << error;
    vault->coins = 23;
    vault->slots.push_back({ NOW, make_object_save(0, 1001).objects });
    vault->slots.front().objects.front().wear_pos = 0;
    ASSERT_TRUE(bank_vault_write("one", BANK_SIDE_LIGHT, &error)) << error;
    bank_set_directory_resolver({ });
    bank_vault_forget_all_for_tests();
    write_server_character("one", make_stored_character("Aragorn", 1, 12));
    objects_json::ObjectSaveData emptied = make_object_save(27, 1001);
    emptied.objects.clear();
    write_server_objects("one", "Aragorn", emptied);

    const codec::Result<dto::BankVaultRecord> deposited
        = codec::decode_vault(server_file(FIRST_EMAIL, bank_side_file_name(BANK_SIDE_LIGHT)));
    ASSERT_TRUE(deposited);
    const dto::InventoryBundleRecord inventory = server_inventory(FIRST_EMAIL, "aragorn");
    ASSERT_TRUE(repository.commit_bank_transaction(ARAGORN, VaultStore::Side::LIGHT,
        *deposited.value(), server_character(FIRST_EMAIL, "aragorn"), &inventory));
    expect_same_records();
}

TEST_F(CharacterRepositoryParity, ARenameMovesAndRelinksTheSameRecords)
{
    import();
    ASSERT_TRUE(repository.record_last_played(ARAGORN));
    const auto rename_both = [this](CharacterKey key, const char* new_name, int number,
                                 int level) -> void {
        ASSERT_TRUE(account::admin_rename_linked_character(
            SERVER_ROOT, "one", std::string(key.name), new_name, NOW, nullptr, &server_error))
            << server_error;
        // The server's rename leaves the old name inside the character file until its next save.
        write_server_character("one", make_stored_character(new_name, number, level));
        ASSERT_TRUE(repository.rename_character(key, new_name, NOW));
        expect_same_records();
    };
    rename_both(ARAGORN, "Strider", 1, 10);
    EXPECT_EQ(last_played(), "strider");
    rename_both(LEGOLAS, "Greenleaf", 2, 20);
    EXPECT_EQ(last_played(), "strider");

    const StoreResult<dto::ExploitHistory> history = files.load_history({ FIRST_EMAIL, "strider" });
    ASSERT_TRUE(history);
    ASSERT_EQ(history.value()->entries.size(), 2u);
    EXPECT_EQ(history.value()->entries.front().victim_name, "late");
}

TEST_F(CharacterRepositoryParity, ARenameKeepsFieldsTheGameDoesNotKnowAndTheBackup)
{
    import();
    const std::string folder = SCRATCH_ROOT + "/accounts/K-O/" + FIRST_EMAIL;
    std::string history = read_file(folder + "/aragorn.exploits.json");
    history.insert(history.find('{') + 1, "\"later_field\": \"keep me\",");
    write_file(folder + "/aragorn.exploits.json", history);
    write_file(folder + "/aragorn.migration.json", "opaque backup");
    ASSERT_TRUE(repository.rename_character(ARAGORN, "Strider", NOW));
    const std::map<std::string, std::string> after = read_tree(folder);
    EXPECT_EQ(after.at("strider.exploits.json"), history);
    EXPECT_EQ(after.at("strider.migration.json"), "opaque backup");
    EXPECT_EQ(after.count("aragorn.migration.json"), 0u);
    EXPECT_NE(repository.find_player("strider"), nullptr);
}

TEST_F(CharacterRepositoryParity, ARenameIsRefusedWhereTheServerRefusesIt)
{
    import();
    const std::map<std::string, std::string> before = repository_records();
    const auto expect_both_refuse = [this](CharacterKey key, const std::string& new_name,
                                        const std::string& text, StoreError reason) -> void {
        EXPECT_FALSE(account::admin_rename_linked_character(
            SERVER_ROOT, "one", std::string(key.name), new_name, NOW, nullptr, &server_error));
        EXPECT_EQ(server_error, text);
        EXPECT_EQ(error_of(repository.rename_character(key, new_name, NOW)), reason);
    };
    expect_both_refuse(ARAGORN, "aragorn", "The new character name is the same as the old one.",
        StoreError::ALREADY_EXISTS);
    expect_both_refuse(ARAGORN, "Legolas", "This account already has a character named 'legolas'.",
        StoreError::ALREADY_EXISTS);
    expect_both_refuse({ FIRST_EMAIL, "Gimli" }, "Strider",
        "Character is not linked to this account.", StoreError::NOT_FOUND);
    EXPECT_EQ(repository_records(), before);
    EXPECT_EQ(server_records(), before);
}

// The server checks the new name against the renamed character's own account only, so two accounts
// can end up listing one name. The repository refuses a name any account lists.
TEST_F(CharacterRepositoryParity, ARenameOntoAnotherAccountsNameIsRefusedOnlyByTheRepository)
{
    import();
    const std::map<std::string, std::string> before = repository_records();
    EXPECT_TRUE(account::admin_rename_linked_character(
        SERVER_ROOT, "one", "aragorn", "gimli", NOW, nullptr, &server_error));
    EXPECT_EQ(
        error_of(repository.rename_character(ARAGORN, "Gimli", NOW)), StoreError::ALREADY_EXISTS);
    EXPECT_EQ(repository_records(), before);
}

TEST_F(CharacterRepositoryParity, ImportInvalidatesAnIndexBuiltOverTheEmptyStore)
{
    storage::PlayerFiles other(store);
    repo::CharacterRepository earlier({ other, other, other, other, store }, prototypes, log);
    ASSERT_TRUE(earlier.rebuild_index());
    ASSERT_TRUE(earlier.index_current());
    import();
    EXPECT_FALSE(earlier.index_current());
    dto::CharacterRecord duplicate = server_character(FIRST_EMAIL, "aragorn");
    duplicate.persistent_id = PersistentId { 9u };
    const std::map<std::string, std::string> before = read_tree(SCRATCH_ROOT);
    EXPECT_EQ(error_of(earlier.create_character(SECOND_EMAIL, { duplicate, { }, { } }, NOW)),
        StoreError::INDEX_STALE);
    EXPECT_EQ(read_tree(SCRATCH_ROOT), before);
}

TEST_F(CharacterRepositoryParity, AnotherAdapterCannotRestoreADeletedCharacterWithAStaleSave)
{
    import();
    storage::PlayerFiles other(store);
    repo::CharacterRepository second({ other, other, other, other, store }, prototypes, log);
    ASSERT_TRUE(second.rebuild_index());
    const dto::CharacterRecord original = server_character(FIRST_EMAIL, "aragorn");
    ASSERT_TRUE(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    const std::map<std::string, std::string> after_delete = read_tree(SCRATCH_ROOT);
    EXPECT_EQ(error_of(second.save(ARAGORN, original, nullptr)), StoreError::INDEX_STALE);
    EXPECT_EQ(read_tree(SCRATCH_ROOT), after_delete);
    ASSERT_TRUE(second.rebuild_index());
    EXPECT_EQ(error_of(second.save(ARAGORN, original, nullptr)), StoreError::NOT_FOUND);
}

TEST_F(CharacterRepositoryParity, ABackupAlonePreventsRemovalFromTheRoster)
{
    import();
    const std::string prefix = SCRATCH_ROOT + "/accounts/K-O/" + FIRST_EMAIL + "/legolas";
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(prefix + ".character.json", error)) << error.message();
    std::ofstream(prefix + ".migration.json") << "opaque backup";
    ASSERT_EQ(read_file(prefix + ".migration.json"), "opaque backup");
    ASSERT_TRUE(repository.rebuild_index());
    const std::map<std::string, std::string> before = read_tree(SCRATCH_ROOT);
    for (const CharacterStore::Removal removal : { CharacterStore::Removal::ARCHIVE, CharacterStore::Removal::ERASE }) {
        EXPECT_FALSE(repository.delete_character(LEGOLAS, removal, NOW));
        EXPECT_EQ(read_tree(SCRATCH_ROOT), before);
        EXPECT_NE(repository.find_player("legolas"), nullptr);
    }
}

TEST_F(CharacterRepositoryParity, ACharacterWhoseFileDisappearedOrBrokeCanStillBeRemoved)
{
    import();
    const std::string folder = SCRATCH_ROOT + "/accounts/K-O/" + FIRST_EMAIL;
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(folder + "/legolas.character.json", error))
        << error.message();
    ASSERT_TRUE(repository.delete_character(LEGOLAS, CharacterStore::Removal::ARCHIVE, NOW));
    EXPECT_EQ(repository.find_player("legolas"), nullptr);

    // A damaged character has no ID to archive it under, but it can be erased.
    ASSERT_TRUE(std::filesystem::exists(folder + "/aragorn.exploits.json", error));
    write_file(folder + "/aragorn.character.json", "{");
    const std::map<std::string, std::string> before = read_tree(SCRATCH_ROOT);
    EXPECT_EQ(error_of(repository.delete_character(ARAGORN, CharacterStore::Removal::ARCHIVE, NOW)),
        StoreError::CORRUPT_DATA);
    EXPECT_EQ(read_tree(SCRATCH_ROOT), before);
    ASSERT_TRUE(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    EXPECT_FALSE(std::filesystem::exists(folder + "/aragorn.character.json", error));
    EXPECT_FALSE(std::filesystem::exists(folder + "/aragorn.objects.json", error));
    EXPECT_FALSE(std::filesystem::exists(folder + "/aragorn.exploits.json", error));
    ASSERT_TRUE(repository.rebuild_index());
    EXPECT_EQ(repository.find_player("aragorn"), nullptr);
    EXPECT_EQ(repository.find_player("legolas"), nullptr);
}

TEST_F(CharacterRepositoryParity, ADeletionRemovesTheSameRecords)
{
    import();
    ASSERT_TRUE(repository.record_last_played(ARAGORN));
    const auto delete_both = [this](CharacterKey key, CharacterStore::Removal removal) -> void {
        ASSERT_TRUE(account::admin_delete_linked_character(
            SERVER_ROOT, "one", std::string(key.name), NOW, nullptr, &server_error))
            << server_error;
        ASSERT_TRUE(repository.delete_character(key, removal, NOW));
        expect_same_records();
    };
    delete_both(ARAGORN, CharacterStore::Removal::ARCHIVE);
    EXPECT_EQ(last_played(), "");
    const std::string archive
        = SCRATCH_ROOT + "/archive/1/accounts/K-O/" + FIRST_EMAIL + "/aragorn";
    for (const std::string asset : { ".character.json", ".objects.json", ".exploits.json" }) {
        EXPECT_FALSE(read_file(archive + asset).empty()) << asset;
    }
    delete_both(LEGOLAS, CharacterStore::Removal::ERASE);
    std::error_code error;
    EXPECT_FALSE(std::filesystem::exists(SCRATCH_ROOT + "/archive/2", error));

    // Both sides refuse the same second deletion.
    EXPECT_FALSE(account::admin_delete_linked_character(
        SERVER_ROOT, "one", "legolas", NOW, nullptr, &server_error));
    EXPECT_EQ(server_error, "Character is not linked to this account.");
    EXPECT_EQ(error_of(repository.delete_character(LEGOLAS, CharacterStore::Removal::ERASE, NOW)),
        StoreError::NOT_FOUND);
}

// Leaves an unfinished commit's reservation beside the account file, which every change but a
// plain save or an event has to write.
TEST_F(CharacterRepositoryParity, AChangeTheFilesRefuseLeavesEveryFileAlone)
{
    import();
    const std::map<std::string, std::string> before = read_tree(SCRATCH_ROOT);
    const std::vector<std::string> folders {
        "accounts/K-O/" + FIRST_EMAIL, "accounts/P-T/" + SECOND_EMAIL
    };
    for (const std::string& folder : folders) {
        make_directory(SCRATCH_ROOT + "/" + folder + "/.rots-txn-account.json");
    }
    const auto expect_refused = [&](const rots::storage_ports::StoreStatus& result) -> void {
        EXPECT_EQ(error_of(result), StoreError::CONFLICT);
        EXPECT_EQ(read_tree(SCRATCH_ROOT), before);
    };
    dto::CharacterRecord boromir = server_character(SECOND_EMAIL, "gimli");
    boromir.name = "Boromir";
    boromir.persistent_id = PersistentId { 9u };
    expect_refused(repository.create_character(SECOND_EMAIL, { boromir, { }, { } }, NOW));
    EXPECT_EQ(repository.find_player("boromir"), nullptr);
    expect_refused(repository.record_last_played(LEGOLAS));
    expect_refused(repository.rename_character(ARAGORN, "Strider", NOW));
    expect_refused(repository.delete_character(ARAGORN, CharacterStore::Removal::ERASE, NOW));
    EXPECT_NE(repository.find_player("aragorn"), nullptr);
    EXPECT_EQ(repository.find_player("strider"), nullptr);

    for (const std::string& folder : folders) {
        ASSERT_TRUE(store.release_empty_reservation(folder + "/account.json"));
    }
    EXPECT_TRUE(repository.rename_character(ARAGORN, "Strider", NOW));
    for (const std::string name : { "aragorn", "strider", "boromir", "example.com", "gimli" }) {
        EXPECT_EQ(log.text.find(name), std::string::npos) << name;
    }
}

TEST_F(CharacterRepositoryParity, RandomRostersAreOrderedAlike)
{
    std::mt19937 random(20261216);
    const auto pick = [&random](int lowest, int highest) -> int {
        return std::uniform_int_distribution<int>(lowest, highest)(random);
    };
    for (int number = 10; number < 50; ++number) {
        // The number keeps the names unique, the random first letter shuffles their order, and few
        // levels make ties common.
        const std::string name
            = std::string(1, static_cast<char>('a' + pick(0, 25))) + "x" + std::to_string(number);
        char_file_u character = make_stored_character(name.c_str(), number, pick(1, 5) * 20);
        character.race = pick(0, 20);
        for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
            character.profs.prof_coof[profession] = pick(0, 4) * 40;
        }
        add_server_character("two", character);
    }
    import();
    account::AccountData account;
    ASSERT_TRUE(account::read_account_file(SERVER_ROOT, "two", &account, &server_error));
    // Damages one character on both sides, which makes it unreadable.
    const std::string damaged = account.characters[7] + ".character.json";
    write_file(SERVER_ROOT + "/accounts/P-T/" + SECOND_EMAIL + "/" + damaged, "{");
    write_file(SCRATCH_ROOT + "/accounts/P-T/" + SECOND_EMAIL + "/" + damaged, "{");

    for (int sort = 0; sort < 5; ++sort) {
        for (int filter = 0; filter < 5; ++filter) {
            SCOPED_TRACE(std::to_string(sort) + " " + std::to_string(filter));
            const std::vector<std::size_t> positions = account::ordered_roster_indices(SERVER_ROOT,
                account, static_cast<account::RosterSort>(sort),
                static_cast<account::RosterFilter>(filter));
            std::vector<std::string> expected;
            for (const std::size_t position : positions) {
                expected.push_back(account.characters[position]);
            }

            const StoreResult<std::vector<repo::RosterEntry>> roster = repository.roster(SECOND_EMAIL,
                static_cast<roster_order::RosterSort>(sort),
                static_cast<roster_order::RosterFilter>(filter));
            ASSERT_TRUE(roster);
            const std::vector<repo::RosterEntry>& entries = *roster.value();
            std::vector<std::string> names;
            for (const repo::RosterEntry& entry : entries) {
                names.push_back(entry.name);
            }
            EXPECT_EQ(names, expected);
            EXPECT_FALSE(names.empty());
        }
    }
}

// Every combination of what the spell leaves and what it does not, on weapons and on armour. An
// enchanted object without a prototype is left out: the next test covers the one difference.
TEST_F(CharacterRepositoryParity, OldEnchantmentsAreRecordedOnTheSameObjects)
{
    std::vector<index_data> numbers(5);
    std::vector<obj_data> objects(5);
    const std::vector<int> item_numbers { 1001, 1002, 1003, 1004, 5410 };
    const std::vector<int> prototype_flags { 0, ITEM_ANTI_GOOD, ITEM_ANTI_EVIL, 0, 0 };
    for (std::size_t index = 0; index < item_numbers.size(); ++index) {
        numbers[index].virt = item_numbers[index];
        objects[index].obj_flags.type_flag = ITEM_WEAPON;
        if (item_numbers[index] == 1004) {
            objects[index].obj_flags.type_flag = ITEM_ARMOR;
        }
        objects[index].obj_flags.extra_flags = prototype_flags[index];
    }
    const ScopedGlobal<index_data*> index_scope(obj_index, numbers.data());
    const ScopedGlobal<obj_data*> object_scope(obj_proto, objects.data());
    const ScopedGlobal<int> top_scope(top_of_objt, static_cast<int>(objects.size()) - 1);

    objects_json::ObjectSaveData save = make_object_save(50, 1001);
    save.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
    save.followers.emplace_back().fol_vnum = 1100;
    for (const int item_number : { 1001, 1002, 1003, 1004, 5410, 9999 }) {
        for (const int caster_flags :
            { 0, ITEM_ANTI_GOOD, ITEM_ANTI_EVIL, ITEM_ANTI_GOOD | ITEM_ANTI_EVIL }) {
            for (const int change : { 0, 1, 2, 3, 4 }) {
                if (item_number == 9999 && change == 0) {
                    continue;
                }
                objects_json::ObjectRecord object;
                object.item_number = item_number;
                object.wear_pos = MAX_WEAR;
                object.extra_flags = ITEM_MAGIC | caster_flags;
                object.affects[0] = { APPLY_OB, 6 };
                if (change == 1) {
                    object.extra_flags = caster_flags;
                } else if (change == 2) {
                    object.affects[0].modifier = 5;
                } else if (change == 3) {
                    object.affects[1] = { APPLY_STR, 1 };
                } else if (change == 4) {
                    object.enchants.push_back({ ENCHANT_OB, ENCHANT_ALIGN_EVIL, 6 });
                }
                save.objects.push_back(object);
                save.followers.front().objects.push_back(object);
            }
        }
    }
    write_file(account::account_character_object_path(SERVER_ROOT, "one", "aragorn"),
        objects_json::serialize_objects_to_json(save));
    import();

    std::string server_bytes;
    ASSERT_TRUE(
        load_object_save_bytes_for_character(SERVER_ROOT, "aragorn", &server_bytes, &server_error))
        << server_error;
    objects_json::ObjectSaveData server_save;
    ASSERT_TRUE(objects_json::object_save_data_from_binary(server_bytes, &server_save));

    const StoreResult<repo::PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_TRUE(player.value()->inventory_upgraded);
    ASSERT_TRUE(player.value()->inventory);
    const codec::Result<std::string> encoded = codec::encode_inventory(*player.value()->inventory);
    ASSERT_TRUE(encoded);
    objects_json::ObjectSaveData repository_save;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(*encoded.value(), &repository_save));
    EXPECT_EQ(repository_save.version, objects_json::OBJECTS_SCHEMA_VERSION);
    EXPECT_EQ(objects_json::first_differing_field(repository_save, server_save), "");
    std::size_t recorded = 0;
    for (const objects_json::ObjectRecord& object : repository_save.objects) {
        recorded += object.enchants.size();
    }
    // Four enchanted copies of each of the three weapons, and the 24 already recorded.
    EXPECT_EQ(recorded, 36u);

    // Once saved, the next login finds nothing to record.
    ASSERT_TRUE(repository.save(ARAGORN, player.value()->character, &*player.value()->inventory));
    const StoreResult<repo::PlayerAggregate> again = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(again);
    EXPECT_FALSE(again.value()->inventory_upgraded);
    const codec::Result<std::string> encoded_again = codec::encode_inventory(*again.value()->inventory);
    ASSERT_TRUE(encoded_again);
    objects_json::ObjectSaveData second_save;
    ASSERT_TRUE(objects_json::deserialize_objects_from_json(*encoded_again.value(), &second_save));
    EXPECT_EQ(objects_json::first_differing_field(second_save, server_save), "");
}

// The server marks such a save as current, and never looks at its objects again.
TEST_F(CharacterRepositoryParity, AnEnchantedObjectWithoutAPrototypeIsNamedByALaterLogin)
{
    constexpr int sword = 1001;
    constexpr int later_sword = 9999;
    std::vector<index_data> numbers(2);
    std::vector<obj_data> objects(2);
    numbers[0].virt = sword;
    numbers[1].virt = later_sword;
    objects[0].obj_flags.type_flag = ITEM_WEAPON;
    objects[1].obj_flags.type_flag = ITEM_WEAPON;
    const ScopedGlobal<index_data*> index_scope(obj_index, numbers.data());
    const ScopedGlobal<obj_data*> object_scope(obj_proto, objects.data());
    const ScopedGlobal<int> top_scope(top_of_objt, 0);

    objects_json::ObjectSaveData save = make_object_save(50, sword);
    save.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
    save.objects.clear();
    for (const int item_number : { sword, later_sword }) {
        objects_json::ObjectRecord object;
        object.item_number = item_number;
        object.wear_pos = MAX_WEAR;
        object.extra_flags = ITEM_MAGIC | ITEM_ANTI_GOOD;
        object.affects[0] = { APPLY_OB, 6 };
        save.objects.push_back(object);
    }
    write_file(account::account_character_object_path(SERVER_ROOT, "one", "aragorn"),
        objects_json::serialize_objects_to_json(save));
    import();

    const StoreResult<repo::PlayerAggregate> player = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    EXPECT_FALSE(player.value()->inventory_upgraded);
    ASSERT_TRUE(player.value()->inventory);
    EXPECT_EQ(player.value()->inventory->schema_version, 1u);
    EXPECT_EQ(player.value()->inventory->objects[0].enchants.size(), 1u);
    EXPECT_TRUE(player.value()->inventory->objects[1].enchants.empty());
    ASSERT_TRUE(repository.save(ARAGORN, player.value()->character, &*player.value()->inventory));

    // The same world with every prototype.
    top_of_objt = 1;
    const StoreResult<repo::PlayerAggregate> again = repository.load_for_login(ARAGORN);
    ASSERT_TRUE(again);
    EXPECT_TRUE(again.value()->inventory_upgraded);
    const dto::InventoryBundleRecord& inventory = *again.value()->inventory;
    EXPECT_EQ(inventory.schema_version, 2u);
    ASSERT_EQ(inventory.objects.size(), 2u);
    for (const dto::ObjectRecord& object : inventory.objects) {
        ASSERT_EQ(object.enchants.size(), 1u) << object.prototype.value();
        EXPECT_EQ(object.enchants[0].alignment, ENCHANT_ALIGN_EVIL) << object.prototype.value();
    }
}

// The two stores work on one folder here, with no import between them.
TEST_F(CharacterRepositoryParity, OpensTheServersOwnFilesAndTheServerReadsWhatItSaves)
{
    write_server_vault(23);
    const std::map<std::string, std::string> before = read_tree(SERVER_ROOT);
    storage::AtomicFileStore shared_store(make_directory(SERVER_ROOT), log);
    storage::PlayerFiles shared(shared_store);
    repo::CharacterRepository opened({ shared, shared, shared, shared, shared_store }, prototypes, log);
    ASSERT_TRUE(opened.rebuild_index()) << log.text;
    for (const std::string_view name : { "aragorn", "legolas", "gimli" }) {
        EXPECT_NE(opened.find_player(name), nullptr) << name;
    }
    const StoreResult<dto::BankVaultRecord> vault = shared.load_vault(FIRST_EMAIL, VaultStore::Side::LIGHT);
    ASSERT_TRUE(vault);
    EXPECT_EQ(vault.value()->coins, 23);
    const StoreResult<dto::InventoryBundleRecord> inventory = shared.load_inventory(ARAGORN);
    ASSERT_TRUE(inventory);
    EXPECT_EQ(inventory.value()->gold, 50);

    dto::CharacterRecord character = server_character(FIRST_EMAIL, "aragorn");
    character.level = 11;
    dto::InventoryBundleRecord emptied = *inventory.value();
    emptied.gold = 27;
    dto::BankVaultRecord fuller = *vault.value();
    fuller.coins = 46;
    ASSERT_TRUE(opened.commit_bank_transaction(
        ARAGORN, VaultStore::Side::LIGHT, fuller, character, &emptied));
    dto::ExploitEntry event;
    event.victim_name = "newest";
    ASSERT_TRUE(opened.append_exploits(ARAGORN, { event }));
    ASSERT_TRUE(opened.record_last_played(ARAGORN));

    char_file_u stored { };
    ASSERT_TRUE(account::read_account_character_file(
        SERVER_ROOT, "one", "aragorn", &stored, &server_error))
        << server_error;
    EXPECT_EQ(stored.level, 11);
    EXPECT_EQ(server_gold("one", "aragorn"), 27);
    std::vector<exploit_record> history;
    ASSERT_TRUE(account::read_account_exploit_file(
        SERVER_ROOT, "one", "aragorn", &history, &server_error))
        << server_error;
    ASSERT_EQ(history.size(), 3u);
    EXPECT_STREQ(history.front().chVictimName, "newest");
    EXPECT_EQ(server_vault_coins(), 46);

    // Every save replaced one of the server's files. None went anywhere else.
    const std::map<std::string, std::string> after = read_tree(SERVER_ROOT);
    EXPECT_EQ(paths_of(after), paths_of(before));
}

// An account can name a subfolder for gear. The server reads it there, but resets the path on its
// next account write without moving the file.
TEST_F(CharacterRepositoryParity, GearFromASubfolderSurvivesTheServersNextAccountWrite)
{
    const std::string folder = SERVER_ROOT + "/accounts/K-O/" + FIRST_EMAIL;
    std::string account = read_file(folder + "/account.json");
    constexpr std::string_view USUAL_PATH = "\"aragorn.objects.json\"";
    const std::size_t path_start = account.find(USUAL_PATH);
    ASSERT_NE(path_start, account.npos);
    account.replace(path_start, USUAL_PATH.size(), "\"legacy/aragorn.objects.json\"");
    write_file(folder + "/account.json", account);
    make_directory(folder + "/legacy");
    std::error_code error;
    std::filesystem::rename(
        folder + "/aragorn.objects.json", folder + "/legacy/aragorn.objects.json", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_EQ(server_gold("one", "aragorn"), 50) << "The server follows the account's path";

    storage::AtomicFileStore shared_store(make_directory(SERVER_ROOT), log);
    storage::PlayerFiles shared(shared_store);
    repo::CharacterRepository opened({ shared, shared, shared, shared, shared_store }, prototypes, log);
    ASSERT_TRUE(opened.rebuild_index()) << log.text;
    const StoreResult<repo::PlayerAggregate> player = opened.load_for_login(ARAGORN);
    ASSERT_TRUE(player);
    ASSERT_TRUE(player.value()->inventory);
    dto::InventoryBundleRecord inventory = *player.value()->inventory;
    EXPECT_EQ(inventory.gold, 50);
    inventory.gold = 27;
    ASSERT_TRUE(opened.save(ARAGORN, player.value()->character, &inventory));
    EXPECT_EQ(server_gold("one", "aragorn"), 27);

    account::AccountData written;
    ASSERT_TRUE(account::read_account_file(SERVER_ROOT, "one", &written, &server_error)) << server_error;
    ASSERT_TRUE(account::write_account_file(SERVER_ROOT, written, &server_error)) << server_error;
    EXPECT_EQ(server_gold("one", "aragorn"), 27);

    ASSERT_TRUE(opened.rename_character(ARAGORN, "Strider", NOW));
    EXPECT_EQ(server_gold("one", "strider"), 27);
    EXPECT_TRUE(std::filesystem::exists(folder + "/strider.objects.json", error));
    EXPECT_FALSE(std::filesystem::exists(folder + "/legacy/aragorn.objects.json", error));
}

} // namespace
