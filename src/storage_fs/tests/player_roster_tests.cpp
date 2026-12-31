#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/storage_fs/player_roster.h"
#include "rots/storage_keys/game_player_paths.h"
#include "storage_fixture.h"
#include <array>
#include <limits>
#include <optional>
#include <set>
#include <utility>

using namespace rots::storage_fs;
namespace codec = rots::persistence_codec;
namespace dto = rots::persistence_dto;
namespace disk = std::filesystem;

namespace {

using Kind = RosterProblem::Kind;

// Folder of the account that every case uses.
const std::string ACCOUNT = "accounts/K-O/other@example.com/";

// Returns the ID line of a legacy player file.
std::string id_line(std::string_view id)
{
    std::string line = "idnum       ";
    line.append(id);
    line += '\n';
    return line;
}

// Returns a character's JSON file.
std::string character_json(std::uint64_t id)
{
    dto::CharacterRecord record;
    record.name = "Bob";
    record.persistent_id = rots::domain_ids::PersistentId { id };
    const codec::Result<std::string> encoded = codec::encode_character(record);
    EXPECT_TRUE(encoded);
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

// Returns the record of an account that lists one character for each pair of a name and a path.
std::string account_json(const std::vector<std::pair<std::string, std::string>>& characters,
    std::string_view email = "other@example.com")
{
    dto::AccountRecord record;
    record.schema_version = 1;
    record.account_name = "other";
    record.normalized_email = std::string(email);
    for (const auto& [name, path] : characters) {
        record.characters.push_back(name);
        record.character_links.push_back(
            { name, path, name + ".objects.json", name + ".exploits.json" });
    }
    const codec::Result<std::string> encoded = codec::encode_account(record);
    EXPECT_TRUE(encoded);
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

// Fixture providing scratch-tree helpers for building lib files and checking roster scans.
class PlayerRosterTest : public testing_support::ScratchTree {
protected:
    // Writes one file of the lib, creating its folders.
    void write(std::string_view relative, std::string_view text) const
    {
        const disk::path path = root / relative;
        std::error_code error;
        disk::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream output(path, std::ios::binary);
        output << text;
        output.close();
        ASSERT_TRUE(output.good()) << relative;
    }

    // Returns the names and IDs the scan found, as "bob 42", without repeats.
    static std::set<std::string> taken(const PlayerRoster& roster)
    {
        std::set<std::string> result;
        for (const TakenPlayer& player : roster.players) {
            result.insert(player.name + " " + std::to_string(player.id));
        }
        return result;
    }

    // Returns the kind of the only problem, or nothing when there is none. Fails on several.
    static std::optional<Kind> only_problem(const PlayerRoster& roster)
    {
        EXPECT_LE(roster.problems.size(), 1u);
        if (roster.problems.empty()) {
            return std::nullopt;
        }
        return roster.problems.front().kind;
    }
};

TEST_F(PlayerRosterTest, FindsNothingInAnEmptyOrMissingLib)
{
    for (const disk::path& lib : { root, root / "missing" }) {
        const PlayerRoster roster = scan_player_roster(lib);
        EXPECT_TRUE(roster.accounts.empty());
        EXPECT_TRUE(roster.players.empty());
        EXPECT_TRUE(roster.problems.empty());
    }
}

TEST_F(PlayerRosterTest, ReadsTheNameAndIdsOfEveryFormOfPlayerFile)
{
    // One legacy or JSON player file under players/A-E and the expected scan outcome.
    struct FileCase {
        std::string file; // Name in players/A-E.
        std::string text; // Raw contents written to the player file.
        std::set<std::string> taken; // Expected "name id" pairs reported by the scan.
        std::optional<Kind> problem; // Expected sole problem kind, or nullopt if clean.
        bool irregular = false; // Whether the entry should be flagged as irregular.
    };
    const std::string huge = std::to_string(std::numeric_limits<std::uint64_t>::max());
    const std::vector<FileCase> cases = {
        { "bob", id_line("7"), { "bob 0", "bob 7" }, { } },
        { "BOB", "", { "bob 0" }, { } },
        { "bob", "notes", { "bob 0" }, Kind::NO_ID },
        { "bob", id_line("x"), { "bob 0" }, Kind::DAMAGED_PLAYER },
        { "bob", id_line("-7"), { "bob 0" }, { } },
        { "bob", id_line("7") + id_line("8"), { "bob 0", "bob 7" }, { } },
        { "bob", character_json(7), { "bob 0", "bob 7" }, { } },
        { "bob", "{", { "bob 0" }, Kind::DAMAGED_PLAYER },
        { "bob.1.2.42.4.5", "", { "bob 42" }, { } },
        { "bob.1.2.42.4.5", id_line("7"), { "bob 42", "bob 7" }, { } },
        { "bob.1.2.42.4.5", "notes", { "bob 42" }, { } },
        { "bob.1.2.42.4.5", id_line("x"), { "bob 42" }, Kind::DAMAGED_PLAYER },
        { "bob.1.2.0.4.5", "notes", { "bob 0" }, Kind::NO_ID },
        { "bob.1.2.99999999999999999999.4.5", "", { "bob " + huge }, { } },
        { "bob.bak", id_line("7"), { "bob 0", "bob 7" }, { } },
        { "bob.bak", "notes", { "bob 0" }, Kind::NO_ID },
        { "bob.1.2.42.4", id_line("7"), { "bob 0", "bob 7" }, { } },
        { "bob.x.y.42.z.w", id_line("7"), { "bob 42", "bob 7" }, { }, true },
        { "bob..2.42.4.5", "", { "bob 42" }, { }, true },
        { "bob.1.2.x.4.5", "notes", { "bob 0" }, Kind::NO_ID, true },
    };
    for (const FileCase& file_case : cases) {
        SCOPED_TRACE(file_case.file + ": " + file_case.text);
        const std::string path = "players/A-E/" + file_case.file;
        write(path, file_case.text);
        const PlayerRoster roster = scan_player_roster(root);
        EXPECT_EQ(taken(roster), file_case.taken);
        EXPECT_EQ(only_problem(roster), file_case.problem);
        for (const TakenPlayer& player : roster.players) {
            EXPECT_EQ(player.area, RosterArea::PLAYERS);
            EXPECT_EQ(player.irregular, file_case.irregular);
        }

        for (const RosterProblem& problem : roster.problems) {
            EXPECT_EQ(problem.path.generic_string(), path);
            EXPECT_EQ(problem.name, "bob");
            EXPECT_EQ(problem.irregular, file_case.irregular);
        }
        std::error_code error;
        EXPECT_TRUE(disk::remove(root / path, error)) << error.message();
    }
}

TEST_F(PlayerRosterTest, PassesOverWhatTheGamesIndexNeverReads)
{
    write("players/A-E/.bob", "notes");
    write("players/A-E/CVSbob", "notes");
    write("players/bob", "notes");
    write("players/old/bob", "notes");
    write("accounts/.old/other@example.com/account.json", "{");
    write("accounts/K-O/.old/account.json", "{");
    write("accounts/K-O/notes.txt", "{");
    write("accounts/K-O/empty@example.com/notes.txt", "{");
    write("unclaimed/A-E/bob.claim.json", "{");
    const PlayerRoster roster = scan_player_roster(root);
    EXPECT_TRUE(roster.players.empty());
    EXPECT_TRUE(roster.problems.empty());
}

TEST_F(PlayerRosterTest, FindsTheCharactersOfAnAccount)
{
    write(ACCOUNT + "account.json",
        account_json({ { "bob", "bob.character.json" }, { "amy", "old/amy.character.json" },
            { "eve", "eve.character.json" }, { "zed", "wrong.character.json" } }));
    write(ACCOUNT + "bob.character.json", character_json(7));
    write(ACCOUNT + "old/amy.character.json", character_json(8));
    write(ACCOUNT + "amy.character.json", character_json(9));
    write(ACCOUNT + "zed.character.json", character_json(10));
    const PlayerRoster roster = scan_player_roster(root);
    ASSERT_EQ(roster.accounts.size(), 1u);
    EXPECT_EQ(roster.accounts[0].file, root / ACCOUNT / "account.json");
    EXPECT_EQ(roster.accounts[0].folder, root / "accounts/K-O/other@example.com");
    EXPECT_EQ(roster.accounts[0].record.account_name, "other");
    const std::set<std::string> expected { "bob 0", "bob 7", "amy 0", "amy 8", "amy 9", "eve 0",
        "zed 0", "zed 10" };
    EXPECT_EQ(taken(roster), expected);

    ASSERT_EQ(roster.problems.size(), 2u);
    EXPECT_EQ(roster.problems[0].kind, Kind::MISSING_CHARACTER);
    EXPECT_EQ(roster.problems[0].name, "eve");
    EXPECT_EQ(roster.problems[0].account, 1u);
    EXPECT_EQ(roster.problems[0].character, 3u);
    EXPECT_EQ(roster.problems[1].kind, Kind::WRONG_LINK);
    EXPECT_EQ(roster.problems[1].name, "zed");
}

TEST_F(PlayerRosterTest, FindsTheFolderOfARecordFiledOutsideIt)
{
    write("accounts/A-E/other.json", account_json({ { "bob", "bob.character.json" } }));
    write(ACCOUNT + "bob.character.json", character_json(7));
    const PlayerRoster filed = scan_player_roster(root);
    EXPECT_EQ(taken(filed), (std::set<std::string> { "bob 0", "bob 7" }));
    EXPECT_TRUE(filed.problems.empty());

    write("accounts/A-E/other.json", account_json({ { "bob", "bob.character.json" } }, ""));
    const PlayerRoster without_email = scan_player_roster(root);
    ASSERT_EQ(without_email.accounts.size(), 1u);
    EXPECT_TRUE(without_email.accounts[0].folder.empty());
    EXPECT_EQ(taken(without_email), (std::set<std::string> { "bob 0" }));
    EXPECT_EQ(only_problem(without_email), Kind::MISSING_EMAIL);
}

TEST_F(PlayerRosterTest, ReportsEveryBadAccountInPathOrder)
{
    write("accounts/A-E/amy@example.com/account.json", account_json({ }));
    write("accounts/F-J/bad@example.com/account.json", "{");
    std::error_code error;
    disk::create_directories(root / ACCOUNT / "account.json", error);
    ASSERT_FALSE(error) << error.message();
    const PlayerRoster roster = scan_player_roster(root);
    ASSERT_EQ(roster.problems.size(), 3u);
    EXPECT_EQ(roster.problems[0].kind, Kind::MISPLACED_ACCOUNT);
    EXPECT_EQ(roster.problems[1].kind, Kind::DAMAGED_ACCOUNT);
    EXPECT_EQ(roster.problems[2].kind, Kind::NOT_A_FILE);
    for (std::size_t index = 0; index < roster.problems.size(); ++index) {
        EXPECT_EQ(roster.problems[index].account, index + 1);
    }
}

TEST_F(PlayerRosterTest, FindsUnclaimedCharacters)
{
    write("unclaimed/A-E/bob.character.json", character_json(7));
    write("unclaimed/ZZZ/9lives.character.json", "{");
    const PlayerRoster roster = scan_player_roster(root);
    EXPECT_EQ(taken(roster), (std::set<std::string> { "bob 0", "bob 7", "9lives 0" }));
    EXPECT_EQ(only_problem(roster), Kind::DAMAGED_PLAYER);
    for (const TakenPlayer& player : roster.players) {
        EXPECT_EQ(player.area, RosterArea::UNCLAIMED);
    }
}

TEST_F(PlayerRosterTest, CountsAFolderNamedLikeAPlayerFile)
{
    std::error_code error;
    disk::create_directories(root / "players/A-E/bob.1.2.42.4.5", error);
    ASSERT_FALSE(error) << error.message();
    const PlayerRoster roster = scan_player_roster(root);
    ASSERT_EQ(roster.players.size(), 1u);
    EXPECT_EQ(roster.players[0].id, 42u);
    EXPECT_TRUE(roster.players[0].irregular);
    EXPECT_TRUE(roster.problems.empty());
}

TEST_F(PlayerRosterTest, ReportsAFileWhereAFolderBelongs)
{
    constexpr std::array<std::string_view, 5> FOLDERS {
        "accounts", "players", "players/A-E", "unclaimed", "unclaimed/ZZZ"
    };
    for (const std::string_view folder : FOLDERS) {
        SCOPED_TRACE(folder);
        write(folder, "");
        const PlayerRoster roster = scan_player_roster(root);
        EXPECT_EQ(only_problem(roster), Kind::NOT_A_FOLDER);
        std::error_code error;
        disk::remove_all(root / folder, error);
        EXPECT_FALSE(error) << error.message();
    }
}

TEST_F(PlayerRosterTest, NeverFollowsALink)
{
    const std::string linked_record = account_json({ { "bob", "old/bob.character.json" } });
    // Each case puts a link at path, after writing the account's record when that is under ACCOUNT.
    const std::vector<std::string> link_paths {
        "accounts", "accounts/K-O", "accounts/K-O/other@example.com",
        ACCOUNT + "account.json", ACCOUNT + "old", ACCOUNT + "old/bob.character.json",
        "players", "players/A-E", "players/A-E/bob", "players/A-E/bob.1.2.42.4.5",
        "unclaimed", "unclaimed/A-E", "unclaimed/A-E/bob.character.json"
    };
    constexpr std::array<std::string_view, 3> AREAS { "accounts", "players", "unclaimed" };
    for (const std::string& path : link_paths) {
        SCOPED_TRACE(path);
        write("elsewhere/bob", id_line("7"));
        std::error_code error;
        disk::create_directories((root / path).parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        if (path.find(ACCOUNT + "old") == 0) {
            write(ACCOUNT + "account.json", linked_record);
        }

        disk::create_symlink(root / "elsewhere", root / path, error);
        if (error) {
            GTEST_SKIP() << "This host does not allow links: " << error.message();
        }

        const PlayerRoster roster = scan_player_roster(root);
        EXPECT_EQ(only_problem(roster), Kind::LINK);
        EXPECT_EQ(taken(roster).count("bob 7"), 0u);
        for (const std::string_view folder : AREAS) {
            disk::remove_all(root / folder, error);
            EXPECT_FALSE(error) << error.message();
        }
    }
}

TEST_F(PlayerRosterTest, NeverFollowsALinkedLetterFolderThatARecordOutsideItPointsInto)
{
    write("accounts/A-E/other.json", account_json({ { "bob", "bob.character.json" } }));
    write("elsewhere/other@example.com/bob.character.json", character_json(7));
    std::error_code error;
    disk::create_directory_symlink(root / "elsewhere", root / "accounts/K-O", error);
    if (error) {
        GTEST_SKIP() << "This host does not allow links: " << error.message();
    }

    const PlayerRoster roster = scan_player_roster(root);
    EXPECT_EQ(taken(roster), (std::set<std::string> { "bob 0" }));
    // The scan reports the folder for Bob, and again when it comes to the folder itself.
    ASSERT_EQ(roster.problems.size(), 2u);
    EXPECT_EQ(roster.problems[0].name, "bob");
    for (const RosterProblem& problem : roster.problems) {
        EXPECT_EQ(problem.kind, Kind::LINK);
        EXPECT_EQ(problem.path, disk::path("accounts/K-O"));
    }
}

TEST_F(PlayerRosterTest, ReadsNoFileOverTheLimit)
{
    constexpr std::array<std::pair<int, Kind>, 2> SIZE_CASES { {
        { 0, Kind::NO_ID },
        { 1, Kind::TOO_LARGE },
    } };
    for (const auto& [extra, problem] : SIZE_CASES) {
        write("players/A-E/bob", "");
        std::error_code error;
        disk::resize_file(root / "players/A-E/bob", MAX_PLAYER_FILE_BYTES + extra, error);
        ASSERT_FALSE(error) << error.message();
        const PlayerRoster roster = scan_player_roster(root);
        EXPECT_EQ(only_problem(roster), problem);
    }

    const rots::outcome::Outcome<std::string, FileReadFailure> refused = read_player_file(root / "players/A-E/bob");
    ASSERT_FALSE(refused);
    EXPECT_TRUE(refused.error()->too_large);
    const rots::outcome::Outcome<std::string, FileReadFailure> missing = read_player_file(root / "missing");
    ASSERT_FALSE(missing);
    EXPECT_FALSE(missing.error()->too_large);
    EXPECT_TRUE(missing.error()->error);
}

TEST(OwnedAssetPath, AcceptsTheFileItselfOrOneInPlainSubfolders)
{
    const std::string file = "bob.character.json";
    const std::array<std::string, 3> accepted_paths { file, "old/" + file, "a/b/" + file };
    for (const std::string& path : accepted_paths) {
        EXPECT_TRUE(rots::storage_keys::owned_asset_path(path, file)) << path;
    }

    const std::vector<std::string> rejected_paths {
        "", "amy.character.json", "/" + file, "../" + file, "./" + file, "old//" + file,
        "c:/" + file, "old\\x/" + file, "old\\" + file, file + "/", "old/x" + file
    };
    for (const std::string& path : rejected_paths) {
        EXPECT_FALSE(rots::storage_keys::owned_asset_path(path, file)) << path;
    }
}

} // namespace
