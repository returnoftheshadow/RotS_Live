#include "../account_management_identity.h"
#include "../account_management_storage.h"
#include "../exploits_json.h"
#include "../objects_json.h"
#include "../structs.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_import_plan.h"
#include "rots/storage_keys/game_player_paths.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_paths.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
#include <string>

// Compares the offline player import with the conversion the running game performs when a
// character is linked to an account.
namespace {
using namespace rots::storage_fs;
using rots::storage_keys::game_account_folder;
using rots::storage_keys::player_folder;
using rots::storage_keys::unclaimed_file;
namespace disk = std::filesystem;

constexpr char EMAIL[] = "tester@example.com";
constexpr long LINKED_AT = 1700010000;

// Ways the two conversions can agree.
constexpr char SAME[] = "same content"; // Both converted the character.
constexpr char REFUSED[] = "refused by both"; // Neither did.
constexpr char RESCUED[] = "rescued"; // Only the import did, without the damaged end.

// One character's legacy files.
using Snapshot = std::vector<SnapshotFile>;

// Returns the record of an account listing characters, given as a JSON array's contents.
std::string account_json(const std::string& characters)
{
    const rots::persistence_codec::Result<rots::persistence_dto::AccountRecord> parsed = rots::persistence_codec::decode_account(
        R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":[)"
        + characters + "]}");
    EXPECT_TRUE(parsed);
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_account(*parsed.value());
    EXPECT_TRUE(encoded);
    return *encoded.value();
}

void write(const std::string& key, const std::string& bytes)
{
    std::error_code error;
    disk::create_directories(disk::path(key).parent_path(), error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream(key, std::ios::binary) << bytes;
}

std::string read(const disk::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

// Returns a document's content as the offline codec lays it out, or an empty string for one it
// cannot read. The game indents its files; the codec does not.
template <class Record>
std::string canonical(const std::string& bytes,
    rots::persistence_codec::Result<Record> (*decode)(std::string_view),
    rots::persistence_codec::Result<std::string> (*encode)(const Record&))
{
    const rots::persistence_codec::Result<Record> decoded = decode(bytes);
    if (!decoded) {
        return { };
    }
    Record record = *decoded.value();
    record.source_json.clear();
    const rots::persistence_codec::Result<std::string> encoded = encode(record);
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

std::string canonical(const std::string& extension, const std::string& bytes)
{
    using namespace rots::persistence_codec;
    if (extension == ".character.json") {
        return canonical(bytes, decode_character, encode_character);
    }

    if (extension == ".objects.json") {
        return canonical(bytes, decode_inventory, encode_inventory);
    }
    return canonical(bytes, decode_exploits, encode_exploits);
}

std::optional<std::string> fixed_hash(std::string_view) { return "$6$salt$verifier"; }

// Links name in the current directory as the game does. Returns false when the game refuses.
bool game_converts(const std::string& name)
{
    account::AccountData account;
    account::CharacterMigrationData migration;
    std::string error;
    return account::admin_link_and_migrate_character(
        ".", "tester", name, LINKED_AT, &account, &migration, &error);
}

// Converts one character both ways in the current directory, which must be empty. Returns an
// one of the three agreements below, else a label without any saved text.
std::string compare(const std::string& name, const Snapshot& files)
{
    for (const std::string folder : { "accounts", "players", "plrobjs", "exploits" }) {
        for (const std::string bucket : { "A-E", "F-J", "K-O", "P-T", "U-Z", "ZZZ" }) {
            std::error_code error;
            disk::create_directories(disk::path(folder) / bucket, error);
        }
    }
    const std::string folder = game_account_folder(EMAIL);
    write(folder + "account.json", account_json(""));
    for (const SnapshotFile& file : files) {
        write(file.key, file.bytes);
    }

    const rots::outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> unowned = plan_player_import(files, fixed_hash);
    if (!rots::storage_keys::valid_name(name)) {
        // No account can list it, so the game cannot convert it.
        if (unowned && !unowned.value()->held.empty()) {
            return REFUSED;
        }
        return "converted an impossible name";
    }
    Snapshot linked = files;
    linked.push_back({ folder + "account.json", account_json("\"" + name + "\"") });
    const rots::outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> owned = plan_player_import(linked, fixed_hash);
    if (!unowned || !owned) {
        return "refused";
    }

    const bool converted = game_converts(name);
    const bool rescued = !unowned.value()->rescued.empty();
    const bool held = !unowned.value()->held.empty() || !owned.value()->held.empty();
    if (converted && (rescued || held)) {
        return "left out what the game converts";
    }

    if (held) {
        return REFUSED;
    }

    if (rescued) {
        // The game has no result to compare, so both ways into the import must agree.
        if (owned.value()->rescued.size() != 1) {
            return "rescued only without an account";
        }

        for (const std::string extension : { ".character.json", ".objects.json", ".exploits.json" }) {
            const std::string& linked_copy = owned.value()->outputs.at(folder + name + extension);
            if (unowned.value()->outputs.at(unclaimed_file(name, extension)) != linked_copy) {
                return "rescued differently" + extension;
            }
        }
        return RESCUED;
    }

    if (!converted) {
        return "converted what the game refuses";
    }

    for (const std::string extension : { ".character.json", ".objects.json", ".exploits.json" }) {
        const std::string expected = canonical(extension, read(folder + name + extension));
        if (expected.empty()) {
            return "game wrote no readable " + extension;
        }

        if (owned.value()->outputs.at(folder + name + extension) != expected) {
            return "owned" + extension;
        }

        if (unowned.value()->outputs.at(unclaimed_file(name, extension)) != expected) {
            return "unclaimed" + extension;
        }
    }
    return SAME;
}

// Runs each comparison in a fresh folder with an empty player index.
std::string compare_alone(const std::string& name, const Snapshot& files)
{
    const rots_tests::TemporaryWorkingDirectory directory;
    const ScopedPlayerTableReset player_index;
    return compare(name, files);
}

const std::string PLAYER = "#player\nversion     1\nname        Aux\nlevel       19\n"
                           "idnum       75000\nhost        example\n"
                           "description \nline one\nline two~\npref        -2147483648\n"
                           "tactics     99\ncolor_mask  3\ncolorfg     1 2 4 11 22 33\n"
                           "colorbg     3 1 2 0 0 0\ntmpstats    1 2 3 4 5 6\n"
                           "permabil     93 4 5 0\nprof_coef   1 28\ntalks       2 63\n"
                           "skills      9 87\naffect      3 5 9 7 3 1\nend\n";
constexpr char PLAYER_KEY[] = "players/A-E/aragorn.19.1.75000.1700000000.0";

// PLAYER under a name the game accepts.
std::string aragorn()
{
    std::string text = PLAYER;
    text.replace(text.find("Aux"), 3, "Aragorn");
    return text;
}

TEST(PlayerImportParity, UsesTheGamesFoldersForEveryFirstCharacter)
{
    for (const char* name : { "", "9lives", "_x" }) {
        EXPECT_EQ(player_folder(name), account::account_bucket_for_name(name)) << name;
    }

    for (char letter = 'a'; letter <= 'z'; ++letter) {
        const std::string name(1, letter);
        EXPECT_EQ(player_folder(name), account::account_bucket_for_name(name)) << name;
    }
}

TEST(PlayerImportParity, WritesTheSameContentAsTheGameForACharacterWithBelongings)
{
    objects_json::ObjectSaveData objects;
    objects.rent.time = 18722;
    objects.rent.spare3 = 81;
    objects_json::ObjectRecord& item = objects.objects.emplace_back();
    item.version = 7;
    item.item_number = 99876;
    item.enchants.push_back({ 1, 2, -3 });
    item.values[3] = -100;
    objects_json::FollowerData& follower = objects.followers.emplace_back();
    follower.fol_vnum = 45;
    follower.objects.push_back(item);
    objects.aliases.push_back({ "abc", "say test" });
    std::string inventory;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(objects, &inventory));
    exploit_record event { };
    event.iVictimLevel = 42;
    std::string history;
    ASSERT_TRUE(exploits_json::exploit_records_to_binary({ event }, &history));

    EXPECT_EQ(compare_alone("aragorn",
                  { { PLAYER_KEY, aragorn() }, { "plrobjs/A-E/aragorn.obj", inventory },
                      { "exploits/A-E/aragorn.exploits", history } }),
        SAME);
}

TEST(PlayerImportParity, WritesTheSameEmptyRecordsAsTheGameForACharacterWithNothing)
{
    EXPECT_EQ(compare_alone("aragorn", { { PLAYER_KEY, aragorn() } }), SAME);
}

TEST(PlayerImportParity, HoldsWhatTheGameRefuses)
{
    EXPECT_EQ(compare_alone("aragorn",
                  { { PLAYER_KEY, aragorn() }, { "plrobjs/A-E/aragorn.obj", "damaged" } }),
        REFUSED);
    EXPECT_EQ(compare_alone("aragorn",
                  { { PLAYER_KEY, aragorn() }, { "exploits/A-E/aragorn.exploits", "damaged" } }),
        REFUSED);
}

// Runs only when ROTS_PLAYER_SNAPSHOT names an absolute copy of lib with legacy players. Prints
// labels and counts only, because the files hold real players' data. Split by first letter so
// GoogleTest shards can share the work.
class PlayerImportSnapshotParity : public testing::TestWithParam<char> { };

TEST_P(PlayerImportSnapshotParity, AgreesWithTheGameOnEveryCharacter)
{
    const char* directory = std::getenv("ROTS_PLAYER_SNAPSHOT");
    if (!directory) {
        GTEST_SKIP() << "Set ROTS_PLAYER_SNAPSHOT to an offline copy of lib";
    }

    const disk::path root(directory);
    std::map<std::string, int> results;
    const std::string first(1, GetParam());
    const std::string bucket(player_folder(first));
    std::error_code error;
    disk::directory_iterator entry(root / "players" / bucket, error);
    for (; !error && entry != disk::directory_iterator(); entry.increment(error)) {
        const std::string file = entry->path().filename().string();
        if (file.compare(0, 1, first) != 0) {
            continue;
        }

        const std::size_t name_end = file.find('.');
        const std::string name = file.substr(0, name_end);
        Snapshot files { { "players/" + bucket + "/" + file, read(entry->path()) } };
        const std::string inventory = "plrobjs/" + bucket + "/" + name + ".obj";
        const std::string history = "exploits/" + bucket + "/" + name + ".exploits";
        for (const std::string& key : { inventory, history }) {
            std::error_code missing;
            if (disk::exists(root / key, missing)) {
                files.push_back({ key, read(root / key) });
            }
        }
        ++results[compare_alone(name, files)];
    }
    ASSERT_FALSE(error) << error.message();

    int agreed = 0;
    for (const std::string outcome : { SAME, RESCUED, REFUSED }) {
        std::cout << outcome << ": " << results[outcome] << '\n';
        agreed += results[outcome];
        results.erase(outcome);
    }

    for (const std::pair<const std::string, int>& difference : results) {
        ADD_FAILURE() << difference.first << ": " << difference.second;
    }
    std::cout << "characters in agreement: " << agreed << '\n';
}

INSTANTIATE_TEST_SUITE_P(Letters, PlayerImportSnapshotParity, testing::Range('a', '{'));
} // namespace
