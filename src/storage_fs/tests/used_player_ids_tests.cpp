#include "rots/storage_fs/used_player_ids.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_files.h"
#include "rots/storage_fs/player_id_counter.h"
#include "rots/storage_fs/player_roster.h"
#include "storage_fixture.h"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using namespace rots::persistence_dto;
using rots::domain_ids::PersistentId;
namespace codec = rots::persistence_codec;
namespace disk = std::filesystem;

constexpr std::string_view RECORD_PATH = PlayerIdCounter::RECORD_PATH;
// The highest ID that can be recorded, and the highest that a saved character can have.
constexpr std::uint64_t LIMIT = 2147483646;
constexpr std::uint64_t SERVER_MAXIMUM = 2147483647;

// The account that owns Ada.
constexpr std::string_view EMAIL = "ann.smith@example.com";
const std::string ACCOUNT_FOLDER = "accounts/A-E/ann.smith@example.com/";

// Returns Ada's file with this ID.
std::string character_json(std::uint64_t player_id)
{
    CharacterRecord character;
    character.name = "Ada";
    character.persistent_id = PersistentId { player_id };
    const codec::Result<std::string> encoded = codec::encode_character(character);
    EXPECT_TRUE(encoded);
    return encoded ? *encoded.value() : std::string();
}

// Returns the record of an account that lists Ada and keeps her file at this path.
std::string account_json(const std::string& character_path, std::string_view email = EMAIL)
{
    AccountRecord account;
    account.account_name = "login";
    account.normalized_email = std::string(email);
    account.characters = { "ada" };
    account.character_links.push_back({ "ada", character_path, "ada.objects.json", "ada.exploits.json" });
    const codec::Result<std::string> encoded = codec::encode_account(account);
    EXPECT_TRUE(encoded);
    return encoded ? *encoded.value() : std::string();
}

// Returns an old text file with this ID line.
std::string old_player(const std::string& player_id)
{
    return "#player\nversion     1\nname        Ada\nidnum       " + player_id + "\nend\n";
}

// Builds libs file by file.
class UsedPlayerIdSearch : public testing_support::ScratchTree {
protected:
    // Writes one file of the lib, creating its folders.
    void write(const std::string& relative, std::string_view text) const
    {
        const disk::path path = root / relative;
        std::error_code error;
        disk::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        output.close();
        ASSERT_TRUE(output) << relative;
    }

    void make_folder(const std::string& relative) const
    {
        std::error_code error;
        disk::create_directories(root / relative, error);
        ASSERT_FALSE(error) << error.message();
    }

    // Empties the lib for the next case.
    void clear() const
    {
        std::error_code error;
        disk::remove_all(root, error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_TRUE(disk::create_directory(root, error)) << error.message();
    }

    // Returns every path in the lib with its contents, or "folder" for a folder.
    std::map<std::string, std::string> tree() const
    {
        std::map<std::string, std::string> contents;
        std::error_code error;
        const disk::recursive_directory_iterator end;
        for (disk::recursive_directory_iterator entry(root, error); !error && entry != end; entry.increment(error)) {
            const std::string relative = entry->path().lexically_relative(root).generic_string();
            const bool folder = entry->is_directory(error);
            contents[relative] = folder ? "folder" : bytes(relative);
        }
        EXPECT_FALSE(error) << error.message();
        return contents;
    }

    void expect_used(std::uint64_t highest, bool too_high, bool complete) const
    {
        const UsedPlayerIds used = find_used_player_ids(root);
        EXPECT_EQ(used.highest, highest);
        EXPECT_EQ(used.too_high, too_high);
        EXPECT_EQ(used.complete, complete);
    }

    // Does what a host does when it starts, then creates one character. Returns that ID, or nothing
    // when the host may create none because neither the record nor the files can be trusted.
    std::optional<std::uint64_t> first_id_after_boot()
    {
        AtomicFileStore store(root, *this);
        PlayerIdCounter counter(store);
        const bool good_record = static_cast<bool>(counter.highest()); // Before raise_to() repairs it.
        const UsedPlayerIds used = find_used_player_ids(root);
        if (!good_record && !used.complete) {
            return std::nullopt;
        }

        const StoreStatus raised = counter.raise_to(PersistentId { used.highest });
        if (!raised) {
            ADD_FAILURE() << "raise_to() failed with StoreError " << static_cast<int>(*raised.error());
            return std::nullopt;
        }

        const StoreResult<PersistentId> player_id = counter.allocate();
        if (!player_id) {
            ADD_FAILURE() << "allocate() failed with StoreError " << static_cast<int>(*player_id.error());
            return std::nullopt;
        }
        return player_id.value()->value();
    }

    // Saves Ada with this ID through the storage, and makes one more change in a second batch.
    void save_then(std::uint64_t player_id, const std::function<StoreStatus(PlayerFiles&, TransactionGuard&)>& change)
    {
        AtomicFileStore store(root, *this);
        PlayerFiles players(store);
        AccountRecord account;
        account.account_name = "login";
        account.normalized_email = std::string(EMAIL);
        account.characters = { "ada" };
        CharacterRecord character;
        character.name = "Ada";
        character.persistent_id = PersistentId { player_id };
        const StoreResult<std::unique_ptr<TransactionGuard>> creation = store.begin_write();
        ASSERT_TRUE(creation);
        ASSERT_TRUE(players.save(**creation.value(), account));
        ASSERT_TRUE(players.save_character(**creation.value(), EMAIL, character));
        ASSERT_TRUE((*creation.value())->commit());
        if (change) {
            const StoreResult<std::unique_ptr<TransactionGuard>> guard = store.begin_write();
            ASSERT_TRUE(guard);
            ASSERT_TRUE(change(players, **guard.value()));
            ASSERT_TRUE((*guard.value())->commit());
        }
    }
};

// One place where a lib can show that an ID was used.
struct Place {
    std::string description; // For failure messages.
    // Files and their contents, for an ID. A path that ends in '/' is a folder.
    std::function<std::vector<std::pair<std::string, std::string>>(std::uint64_t)> files;
};

// Returns every kind of place, each with its own names, so that all of them fit in one lib.
std::vector<Place> places()
{
    using Files = std::vector<std::pair<std::string, std::string>>;
    return {
        { "a character of an account", [](std::uint64_t player_id) -> Files {
             return { { ACCOUNT_FOLDER + "account.json", account_json("ada.character.json") },
                 { ACCOUNT_FOLDER + "ada.character.json", character_json(player_id) } };
         } },
        { "a character in a subfolder its account names", [](std::uint64_t player_id) -> Files {
             return { { "accounts/K-O/kim@example.com/account.json", account_json("old/ada.character.json", "kim@example.com") },
                 { "accounts/K-O/kim@example.com/old/ada.character.json", character_json(player_id) } };
         } },
        { "the name of an old player file", [](std::uint64_t player_id) -> Files {
             return { { "players/A-E/bob.47.1." + std::to_string(player_id) + ".1700010000.0", "" } };
         } },
        { "the text of an old player file", [](std::uint64_t player_id) -> Files {
             return { { "players/F-J/hal", old_player(std::to_string(player_id)) } };
         } },
        { "a deleted old character", [](std::uint64_t player_id) -> Files {
             return { { "players/ZZZ/cat", old_player(std::to_string(player_id)) } };
         } },
        { "a deleted new character", [](std::uint64_t player_id) -> Files {
             return { { "players/ZZZ/dan.character.json", character_json(player_id) } };
         } },
        { "an unclaimed character", [](std::uint64_t player_id) -> Files {
             return { { "unclaimed/U-Z/una.character.json", character_json(player_id) } };
         } },
        { "an archived character", [](std::uint64_t player_id) -> Files {
             return { { "archive/" + std::to_string(player_id) + "/", "" } };
         } },
    };
}

TEST_F(UsedPlayerIdSearch, FindsNothingInAnEmptyLib)
{
    expect_used(0, false, true);
    EXPECT_TRUE(tree().empty());
}

// Every place holds a lower ID, except the one that must not be missed.
TEST_F(UsedPlayerIdSearch, FindsTheHighestIdInEveryPlace)
{
    for (const Place& highest_place : places()) {
        SCOPED_TRACE(highest_place.description);
        for (const bool alone : { true, false }) {
            SCOPED_TRACE(alone);
            ASSERT_NO_FATAL_FAILURE(clear());
            std::uint64_t lower_id = 100;
            for (const Place& place : places()) {
                const bool holds_highest = place.description == highest_place.description;
                if (alone && !holds_highest) {
                    continue;
                }
                ++lower_id;
                for (const std::pair<std::string, std::string>& file : place.files(holds_highest ? 70000 : lower_id)) {
                    if (file.first.back() == '/') {
                        ASSERT_NO_FATAL_FAILURE(make_folder(file.first));
                    } else {
                        ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
                    }
                }
            }
            expect_used(70000, false, true);
        }
    }
}

TEST_F(UsedPlayerIdSearch, LeavesOutAnIdAboveTheLimitAndSaysSo)
{
    for (const Place& place : places()) {
        SCOPED_TRACE(place.description);
        for (const std::uint64_t player_id : { LIMIT, SERVER_MAXIMUM, SERVER_MAXIMUM + 1, std::uint64_t { 4294967297 } }) {
            SCOPED_TRACE(player_id);
            ASSERT_NO_FATAL_FAILURE(clear());
            ASSERT_NO_FATAL_FAILURE(write("players/P-T/pam", old_player("41")));
            for (const std::pair<std::string, std::string>& file : place.files(player_id)) {
                if (file.first.back() == '/') {
                    ASSERT_NO_FATAL_FAILURE(make_folder(file.first));
                } else {
                    ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
                }
            }
            const bool fits = player_id == LIMIT;
            expect_used(fits ? LIMIT : 41, !fits, true);
        }
    }
}

TEST_F(UsedPlayerIdSearch, CountsNumbersTooLongToReadAsTooHigh)
{
    const std::string huge = "99999999999999999999999999";
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/7"));
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/" + huge));
    expect_used(7, true, true);
    ASSERT_NO_FATAL_FAILURE(clear());
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/7"));
    ASSERT_NO_FATAL_FAILURE(write("players/A-E/bob.47.1." + huge + ".1700010000.0", ""));
    expect_used(7, true, true);
}

TEST_F(UsedPlayerIdSearch, IsIncompleteAfterAnyRosterProblem)
{
    using Files = std::vector<std::pair<std::string, std::string>>;
    // Each case is one way to hide an ID. A path that ends in '/' is a folder.
    const std::vector<std::pair<std::string, Files>> cases {
        { "accounts is a file", { { "accounts", "" } } },
        { "players is a file", { { "players", "" } } },
        { "unclaimed is a file", { { "unclaimed", "" } } },
        { "a letter folder is a file", { { "unclaimed/A-E", "" } } },
        { "damaged account", { { ACCOUNT_FOLDER + "account.json", "{" } } },
        { "account record is a folder", { { ACCOUNT_FOLDER + "account.json/", "" } } },
        { "misplaced account", { { "accounts/K-O/kim@example.com/account.json", account_json("ada.character.json") }, { ACCOUNT_FOLDER + "ada.character.json", character_json(5) } } },
        { "account without email", { { "accounts/K-O/login.json", account_json("ada.character.json", "") } } },
        { "missing character", { { ACCOUNT_FOLDER + "account.json", account_json("ada.character.json") } } },
        { "wrong link", { { ACCOUNT_FOLDER + "account.json", account_json("rob.character.json") }, { ACCOUNT_FOLDER + "ada.character.json", character_json(5) } } },
        { "damaged character", { { ACCOUNT_FOLDER + "account.json", account_json("ada.character.json") }, { ACCOUNT_FOLDER + "ada.character.json", "{" } } },
        { "damaged old player", { { "players/A-E/bob", old_player("x") } } },
        { "old player without an ID", { { "players/A-E/bob", "notes" } } },
        { "damaged deleted character", { { "players/ZZZ/bob", old_player("x") } } },
        { "damaged unclaimed character", { { "unclaimed/A-E/bob.character.json", "{" } } },
        { "unclaimed character is a folder", { { "unclaimed/A-E/bob.character.json/", "" } } },
        { "player file too large", { { "players/A-E/bob.47.1.5.1700010000.0", std::string(MAX_PLAYER_FILE_BYTES + 1, ' ') } } },
    };
    for (const std::pair<std::string, Files>& problem : cases) {
        SCOPED_TRACE(problem.first);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(make_folder("archive/70000"));
        for (const std::pair<std::string, std::string>& file : problem.second) {
            if (file.first.back() == '/') {
                ASSERT_NO_FATAL_FAILURE(make_folder(file.first));
            } else {
                ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
            }
        }
        expect_used(70000, false, false);
    }
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWhenTheArchiveHoldsAnythingButFoldersNamedById)
{
    for (const std::string name : { "abc", "0", "00", "-5", "+5", "65x", "x65", "6.5", "6 5", "0x41" }) {
        SCOPED_TRACE(name);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(make_folder("archive/7"));
        ASSERT_NO_FATAL_FAILURE(make_folder("archive/" + name));
        expect_used(7, false, false);
    }

    for (const std::string name : { "notes.txt", "65" }) {
        SCOPED_TRACE(name);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(make_folder("archive/70"));
        ASSERT_NO_FATAL_FAILURE(write("archive/" + name, ""));
        expect_used(70, false, false);
    }
}

TEST_F(UsedPlayerIdSearch, ReadsAnArchiveFolderWithLeadingZeros)
{
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/7"));
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/065"));
    expect_used(65, false, true);
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWithoutALib)
{
    ASSERT_NO_FATAL_FAILURE(write("file", ""));
    for (const std::string name : { "missing", "missing/lib", "file" }) {
        SCOPED_TRACE(name);
        const UsedPlayerIds used = find_used_player_ids(root / name);
        EXPECT_EQ(used.highest, 0u);
        EXPECT_FALSE(used.too_high);
        EXPECT_FALSE(used.complete);
    }
    EXPECT_FALSE(present("missing"));
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWithACharacterFileItsAccountDoesNotList)
{
    using Files = std::vector<std::pair<std::string, std::string>>;
    const Files listed {
        { ACCOUNT_FOLDER + "account.json", account_json("ada.character.json") },
        { ACCOUNT_FOLDER + "ada.character.json", character_json(41) }
    };
    const std::vector<std::pair<std::string, Files>> cases {
        { "beside a listed character", { listed[0], listed[1], { ACCOUNT_FOLDER + "rob.character.json", character_json(5) } } },
        { "damaged", { listed[0], listed[1], { ACCOUNT_FOLDER + "rob.character.json", "{" } } },
        { "without an account record", { { ACCOUNT_FOLDER + "ada.character.json", character_json(5) } } },
        { "in another account's folder", { listed[0], listed[1], { "accounts/K-O/kim@example.com/ada.character.json", character_json(5) } } }
    };
    for (const std::pair<std::string, Files>& unlisted : cases) {
        SCOPED_TRACE(unlisted.first);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(make_folder("archive/70000"));
        for (const std::pair<std::string, std::string>& file : unlisted.second) {
            ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
        }
        expect_used(70000, false, false);
    }
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWithAnEmptyPlayerFileWhoseNameGivesNoId)
{
    for (const std::string file : { "players/ZZZ/bob", "players/A-E/bob", "players/A-E/bob.47.1.0.1700010000.0" }) {
        SCOPED_TRACE(file);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(write("players/P-T/pam", old_player("41")));
        ASSERT_NO_FATAL_FAILURE(write(file, ""));
        expect_used(41, false, false);
    }
}

TEST_F(UsedPlayerIdSearch, StaysCompleteWithAnEmptyPlayerFileThatHidesNoId)
{
    ASSERT_NO_FATAL_FAILURE(write("players/P-T/pam", old_player("41")));
    // The game's index passes over these.
    for (const std::string file : { "players/A-E/.bob", "players/A-E/CVS", "players/ZZZ/.bob", "players/ZZZ/CVSbob" }) {
        SCOPED_TRACE(file);
        ASSERT_NO_FATAL_FAILURE(write(file, ""));
        expect_used(41, false, true);
    }

    ASSERT_NO_FATAL_FAILURE(write("players/A-E/bob.47.1.65.1700010000.0", ""));
    expect_used(65, false, true);
    ASSERT_NO_FATAL_FAILURE(write("players/ZZZ/cat.47.1.70.1700010000.0", ""));
    expect_used(70, false, true);
}

TEST_F(UsedPlayerIdSearch, StaysCompleteWithEveryOtherFileOfAnAccount)
{
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "account.json", account_json("ada.character.json")));
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "ada.character.json", character_json(41)));
    expect_used(41, false, true);
    for (const std::string name : { "ada.objects.json", "ada.exploits.json", "ada.migration.json",
             "vault_light.json", "vault_dark.json", "vault_third.json", "old/ada.objects.json" }) {
        SCOPED_TRACE(name);
        ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + name, "{}"));
        expect_used(41, false, true);
    }
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWhenTheArchiveIsAFile)
{
    ASSERT_NO_FATAL_FAILURE(write("players/A-E/bob", old_player("41")));
    ASSERT_NO_FATAL_FAILURE(write("archive", ""));
    expect_used(41, false, false);
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWhenLinksStandForTheArchiveOrItsFolders)
{
    for (const std::string link : { "archive", "archive/65", "players" }) {
        SCOPED_TRACE(link);
        ASSERT_NO_FATAL_FAILURE(clear());
        ASSERT_NO_FATAL_FAILURE(make_folder("elsewhere/66"));
        if (link == "archive/65") {
            ASSERT_NO_FATAL_FAILURE(make_folder("archive/7"));
        }
        std::error_code error;
        disk::create_directory_symlink(root / "elsewhere", root / link, error);
        if (error) {
            GTEST_SKIP() << "This host does not allow links: " << error.message();
        }
        EXPECT_FALSE(find_used_player_ids(root).complete);
    }
}

TEST_F(UsedPlayerIdSearch, IsIncompleteWhenTheArchiveCannotBeListed)
{
    ASSERT_NO_FATAL_FAILURE(write("players/A-E/bob", old_player("41")));
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/70000"));
    std::error_code error;
    disk::permissions(root / "archive", disk::perms::none, error);
    ASSERT_FALSE(error) << error.message();
    const disk::directory_iterator probe(root / "archive", error);
    const bool still_listed = !error;
    const UsedPlayerIds used = find_used_player_ids(root);
    disk::permissions(root / "archive", disk::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    if (still_listed) {
        GTEST_SKIP() << "This user or host can list any folder";
    }
    EXPECT_EQ(used.highest, 41u);
    EXPECT_FALSE(used.complete);
}

TEST_F(UsedPlayerIdSearch, StaysCompleteWithoutAnArchiveOrWithEntriesTheGameIgnores)
{
    ASSERT_NO_FATAL_FAILURE(write("players/A-E/bob", old_player("41")));
    expect_used(41, false, true);
    ASSERT_NO_FATAL_FAILURE(make_folder("archive"));
    expect_used(41, false, true);

    // Hidden entries are passed over, even with a number for a name.
    ASSERT_NO_FATAL_FAILURE(write("archive/.notes", ""));
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/.70000"));
    // The folder's name gives the ID, whatever its files hold.
    ASSERT_NO_FATAL_FAILURE(write("archive/65/" + ACCOUNT_FOLDER + "ada.character.json", "damaged"));
    ASSERT_NO_FATAL_FAILURE(write("misc/highest_player_id", "damaged"));
    ASSERT_NO_FATAL_FAILURE(write("accounts/A-E/notes.txt", "notes"));
    expect_used(65, false, true);
}

TEST_F(UsedPlayerIdSearch, WritesNothing)
{
    for (const Place& place : places()) {
        for (const std::pair<std::string, std::string>& file : place.files(70000)) {
            if (file.first.back() == '/') {
                ASSERT_NO_FATAL_FAILURE(make_folder(file.first));
            } else {
                ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
            }
        }
    }
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/2147483647"));
    ASSERT_NO_FATAL_FAILURE(write("archive/notes.txt", "notes"));
    ASSERT_NO_FATAL_FAILURE(write("players/A-E/damaged", "notes"));
    const std::map<std::string, std::string> before = tree();
    expect_used(70000, true, false);
    EXPECT_EQ(tree(), before);
    EXPECT_FALSE(present(RECORD_PATH));
}

// Starting the host

TEST_F(UsedPlayerIdSearch, BootWithADamagedRecordNeverRepeatsAnArchivedCharactersId)
{
    ASSERT_NO_FATAL_FAILURE(save_then(70000, [](PlayerFiles& players, TransactionGuard& batch) -> StoreStatus {
        return players.delete_character(batch, { EMAIL, "Ada" }, CharacterStore::Removal::ARCHIVE);
    }));
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "account.json", R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":[]})"));
    ASSERT_NO_FATAL_FAILURE(write("unclaimed/A-E/bob.character.json", character_json(41)));
    ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), "damaged"));
    expect_used(70000, false, true);
    EXPECT_EQ(first_id_after_boot(), 70001u);
    EXPECT_EQ(bytes(RECORD_PATH), "70001\n");
}

TEST_F(UsedPlayerIdSearch, BootWithoutARecordNeverRepeatsAnUnclaimedCharactersId)
{
    ASSERT_NO_FATAL_FAILURE(save_then(41, nullptr));
    ASSERT_NO_FATAL_FAILURE(write("unclaimed/A-E/bob.character.json", character_json(70000)));
    EXPECT_EQ(first_id_after_boot(), 70001u);
    EXPECT_EQ(bytes(RECORD_PATH), "70001\n");
}

TEST_F(UsedPlayerIdSearch, BootKeepsTheRecordOfAnErasedCharacter)
{
    ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), "70000\n"));
    ASSERT_NO_FATAL_FAILURE(save_then(70000, [](PlayerFiles& players, TransactionGuard& batch) -> StoreStatus {
        return players.delete_character(batch, { EMAIL, "Ada" }, CharacterStore::Removal::ERASE);
    }));
    EXPECT_EQ(find_used_player_ids(root).highest, 0u);
    EXPECT_EQ(first_id_after_boot(), 70001u);
}

TEST_F(UsedPlayerIdSearch, BootRaisesARecordThatIsBehindTheFiles)
{
    ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), "41\n"));
    ASSERT_NO_FATAL_FAILURE(save_then(70000, nullptr));
    EXPECT_EQ(first_id_after_boot(), 70001u);
}

TEST_F(UsedPlayerIdSearch, BootWithABadRecordAndAnIncompleteSearchCreatesNothing)
{
    using Files = std::vector<std::pair<std::string, std::string>>;
    const std::vector<std::pair<std::string, Files>> incomplete_libs {
        { "unlisted character", { { ACCOUNT_FOLDER + "account.json", R"({"version":1,"account_name":"login","normalized_email":"ann.smith@example.com","characters":[]})" }, { ACCOUNT_FOLDER + "ada.character.json", character_json(70000) } } },
        { "character without an account", { { ACCOUNT_FOLDER + "ada.character.json", character_json(70000) } } },
        { "unknown entry in the archive", { { "archive/notes.txt", "70000" } } },
        { "empty file of a deleted character", { { "players/ZZZ/bob", "" } } },
        { "empty player file", { { "players/A-E/bob", "" } } }
    };
    for (const std::pair<std::string, Files>& lib : incomplete_libs) {
        SCOPED_TRACE(lib.first);
        ASSERT_NO_FATAL_FAILURE(clear());
        for (const std::pair<std::string, std::string>& file : lib.second) {
            ASSERT_NO_FATAL_FAILURE(write(file.first, file.second));
        }
        EXPECT_EQ(first_id_after_boot(), std::nullopt) << "without a record";
        EXPECT_FALSE(present("misc"));
        for (const std::string record : { "damaged", "0\n", "" }) {
            SCOPED_TRACE(record);
            ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), record));
            EXPECT_EQ(first_id_after_boot(), std::nullopt);
            EXPECT_EQ(bytes(RECORD_PATH), record);
        }
    }
}

TEST_F(UsedPlayerIdSearch, BootGoesOnOnceAnOperatorListsTheHiddenCharacter)
{
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "ada.character.json", character_json(70000)));
    ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), "damaged"));
    EXPECT_EQ(first_id_after_boot(), std::nullopt);
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "account.json", account_json("ada.character.json")));
    EXPECT_EQ(first_id_after_boot(), 70001u);
}

TEST_F(UsedPlayerIdSearch, BootWithAGoodRecordGoesOnAfterAnIncompleteSearch)
{
    ASSERT_NO_FATAL_FAILURE(write(ACCOUNT_FOLDER + "ada.character.json", character_json(70000)));
    ASSERT_NO_FATAL_FAILURE(write(std::string(RECORD_PATH), "70000\n"));
    EXPECT_FALSE(find_used_player_ids(root).complete);
    for (const std::uint64_t expected : { 70001, 70002 }) {
        EXPECT_EQ(first_id_after_boot(), expected);
    }

    // What the search does find still raises the record.
    ASSERT_NO_FATAL_FAILURE(make_folder("archive/80000"));
    EXPECT_EQ(first_id_after_boot(), 80001u);
}

TEST_F(UsedPlayerIdSearch, FirstBootOfAnEmptyLibStartsAtTwo)
{
    EXPECT_EQ(first_id_after_boot(), 2u);
    EXPECT_EQ(bytes(RECORD_PATH), "2\n");
}

TEST_F(UsedPlayerIdSearch, ACharacterAtTheServersMaximumStopsNoneAndRepeatsNone)
{
    ASSERT_NO_FATAL_FAILURE(save_then(SERVER_MAXIMUM, nullptr));
    expect_used(0, true, true);
    EXPECT_EQ(first_id_after_boot(), 2u);

    ASSERT_NO_FATAL_FAILURE(write("unclaimed/A-E/bob.character.json", character_json(70000)));
    expect_used(70000, true, true);
    // Each start without a saved character still moves on.
    for (const std::uint64_t expected : { 70001, 70002, 70003 }) {
        EXPECT_EQ(first_id_after_boot(), expected);
    }
}

TEST_F(UsedPlayerIdSearch, ACharacterAtTheLimitLeavesNoIdToGive)
{
    ASSERT_NO_FATAL_FAILURE(save_then(LIMIT, nullptr));
    AtomicFileStore store(root, *this);
    PlayerIdCounter counter(store);
    ASSERT_TRUE(counter.raise_to(PersistentId { find_used_player_ids(root).highest }));
    const StoreResult<PersistentId> none_left = counter.allocate();
    ASSERT_FALSE(none_left);
    EXPECT_EQ(*none_left.error(), StoreError::CONFLICT);
}
} // namespace
