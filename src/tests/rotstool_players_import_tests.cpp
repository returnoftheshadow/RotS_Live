#include "../storage_fs/tests/storage_fixture.h"
#include "player_import_report.h"
#include "player_snapshot_reader.h"
#include "rots/account_domain/sha512_crypt_hasher.h"
#include "rots/persistence_codec/player_codec.h"
#include "rotstool_command.h"
#include <atomic>
#include <functional>
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace rotstool;
using rots::storage_fs::SnapshotFile;
namespace disk = std::filesystem;

constexpr char PASSWORD[] = "hunter2abc";

// Scrambles a password of 10 characters as the server saves it.
std::string scrambled(const std::string& password)
{
    std::string saved;
    for (std::size_t index = 0; index < password.size(); ++index) {
        const int next = password[(index + 1) % password.size()];
        saved.push_back(static_cast<char>(((password[index] * 16 + next / 8) & 127) + 32));
    }
    return saved;
}

// Returns a legacy player file.
std::string player_text(const std::string& name, int number)
{
    return "#player\nversion     1\nname        " + name + "\nlevel       20\nidnum       "
        + std::to_string(number) + "\npassword    " + scrambled(PASSWORD) + "\nend\n";
}

// Exit code and both streams of one run.
struct Outcome {
    int code = 0; // Process exit code.
    std::string summary; // Standard output.
    std::string report; // Standard error.
};

// A snapshot with one good and one damaged unowned character and one account, beside an empty
// private destination.
class PlayersImport : public rots::storage_fs::testing_support::ScratchTree {
protected:
    void SetUp() override
    {
        ScratchTree::SetUp();
        ASSERT_FALSE(root.empty());
        std::error_code error;
        ASSERT_TRUE(disk::create_directories(root / "result", error)) << error.message();
        disk::permissions(root / "result", disk::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();
        make_letter_folders();
        write("players/F-J/frodo.20.1.42.1700000000.0", player_text("Frodo", 42));
        write("players/A-E/bilbo.20.1.43.1700000000.0", player_text("Bilbo", 43));
        write("plrobjs/A-E/bilbo.obj", "damaged");
        write("players/ZZZ/gone", "deleted");
        write("exploits/F-J/frodo.exploits", std::string(80, '\0'));
        write("accounts/P-T/tester@example.com/account.json",
            R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":[]})");
    }

    // Makes every folder a complete copy has, as make setup does for a game.
    void make_letter_folders() const
    {
        for (const std::string folder : { "players", "accounts", "plrobjs", "exploits" }) {
            for (const std::string letters : { "A-E", "F-J", "K-O", "P-T", "U-Z", "ZZZ" }) {
                std::error_code error;
                disk::create_directories(root / "lib" / folder / letters, error);
                ASSERT_FALSE(error) << error.message();
            }
        }
    }

    // Removes a snapshot folder and everything in it.
    void remove_folder(const std::string& key) const
    {
        std::error_code error;
        disk::remove_all(root / "lib" / key, error);
        ASSERT_FALSE(error) << error.message();
    }

    // Replaces the destination with a new, empty and private one.
    void renew_result() const
    {
        std::error_code error;
        disk::remove_all(root / "result", error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_TRUE(disk::create_directory(root / "result", error)) << error.message();
        disk::permissions(root / "result", disk::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();
    }

    // Writes one snapshot file, creating its folders.
    void write(const std::string& key, const std::string& contents) const
    {
        const disk::path path = root / "lib" / key;
        std::error_code error;
        disk::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream(path, std::ios::binary) << contents;
    }

    // Runs the command on the snapshot with extra arguments.
    Outcome run(const std::vector<std::string>& extra = { }) const
    {
        std::vector<std::string> arguments { "players", "import", "--source",
            (root / "lib").string(), "--destination", (root / "result").string(), "--producer",
            "jammy-i386" };
        arguments.insert(arguments.end(), extra.begin(), extra.end());
        std::ostringstream out;
        std::ostringstream err;
        Outcome outcome;
        outcome.code = run_rotstool(arguments, out, err);
        outcome.summary = out.str();
        outcome.report = err.str();
        return outcome;
    }

    // Returns every file below folder with its contents.
    std::map<std::string, std::string> files(const std::string& folder) const
    {
        std::map<std::string, std::string> result;
        std::error_code error;
        disk::recursive_directory_iterator entry(root / folder, error);
        for (; !error && entry != disk::recursive_directory_iterator(); entry.increment(error)) {
            if (entry->is_regular_file(error)) {
                const std::string key = entry->path().lexically_relative(root).generic_string();
                result[key] = bytes(key);
            }
        }
        EXPECT_FALSE(error) << error.message();
        return result;
    }
};

TEST_F(PlayersImport, NamesHeldFilesAndPublishesNothingUntilTheirCountIsAccepted)
{
    const Outcome refused = run();
    EXPECT_EQ(refused.code, 1);
    EXPECT_NE(refused.report.find("HELD players file=plrobjs/A-E/bilbo.obj character=bilbo reason=INVALID_INVENTORY"),
        std::string::npos)
        << refused.report;
    EXPECT_NE(refused.report.find("REVIEW_HELD_ENTRIES"), std::string::npos);
    EXPECT_NE(refused.summary.find(" held=1 "), std::string::npos) << refused.summary;
    EXPECT_TRUE(files("result").empty());

    EXPECT_EQ(run({ "--accept-held", "2" }).code, 1);
    EXPECT_TRUE(files("result").empty());

    const std::map<std::string, std::string> before = files("lib");
    const Outcome accepted = run({ "--accept-held", "1" });
    EXPECT_EQ(accepted.code, 0) << accepted.report;
    EXPECT_NE(accepted.summary.find("publication=complete cleanup=clean verification=passed"),
        std::string::npos);
    EXPECT_NE(accepted.summary.find("files=5 accounts=1 vaults=0 owned=0 unclaimed=1 staff_only=0 "
                                    "without_inventory=1 without_history=0 held=1 rescued=0 leftovers=0 orphans=0 archived=1 unrelated=0"),
        std::string::npos)
        << accepted.summary;
    EXPECT_EQ(files("lib"), before);
    const std::map<std::string, std::string> published = files("result");
    EXPECT_EQ(published.size(), 5u);
    EXPECT_EQ(published.count("result/accounts/P-T/tester@example.com/account.json"), 1u);
    EXPECT_EQ(published.count("result/unclaimed/F-J/frodo.character.json"), 1u);
}

TEST_F(PlayersImport, StoresAHashTheOldPasswordOpensAndNeverThePasswordItself)
{
    const Outcome outcome = run({ "--accept-held", "1" });
    ASSERT_EQ(outcome.code, 0) << outcome.report;
    const std::map<std::string, std::string> published = files("result");
    const rots::persistence_codec::Result<rots::persistence_dto::ClaimRecord> claim = rots::persistence_codec::decode_claim(
        published.at("result/unclaimed/F-J/frodo.claim.json"));
    ASSERT_TRUE(claim);
    const std::string& hash = claim.value()->password_hash;
    EXPECT_EQ(hash.find("$6$rounds=20000$"), 0u) << hash;
    rots::account_domain::Sha512CryptHasher hasher;
    EXPECT_TRUE(hasher.matches(PASSWORD, hash));
    EXPECT_FALSE(hasher.matches("hunter2abd", hash));

    std::string everything = outcome.report + outcome.summary;
    for (const std::pair<const std::string, std::string>& file : published) {
        everything += file.second;
    }
    EXPECT_EQ(everything.find(PASSWORD), std::string::npos);
    EXPECT_EQ(everything.find(scrambled(PASSWORD)), std::string::npos);
    EXPECT_EQ((outcome.report + outcome.summary).find("$6$"), std::string::npos);
}

TEST_F(PlayersImport, RefusesADamagedAccountAndNamesItsFile)
{
    write("accounts/P-T/tester@example.com/account.json", "{");
    const Outcome outcome = run({ "--accept-held", "1" });
    EXPECT_EQ(outcome.code, 1);
    EXPECT_NE(outcome.report.find("ERROR validate players "
                                  "file=accounts/P-T/tester@example.com/account.json "
                                  "reason=INVALID_ACCOUNT"),
        std::string::npos)
        << outcome.report;
    EXPECT_TRUE(files("result").empty());
}

TEST_F(PlayersImport, RefusesAnOccupiedOrOverlappingDestination)
{
    ASSERT_EQ(run({ "--accept-held", "1" }).code, 0);
    const std::map<std::string, std::string> published = files("result");
    const Outcome again = run({ "--accept-held", "1" });
    EXPECT_EQ(again.code, 1);
    EXPECT_NE(again.report.find("DESTINATION_NOT_EMPTY"), std::string::npos);
    EXPECT_EQ(files("result"), published);

    std::error_code error;
    const disk::path inside = root / "lib" / "players" / "result";
    ASSERT_TRUE(disk::create_directory(inside, error)) << error.message();
    disk::permissions(inside, disk::perms::owner_all, error);
    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string> arguments { "players", "import", "--source",
        (root / "lib").string(), "--destination", inside.string(), "--producer", "jammy-i386" };
    EXPECT_EQ(run_rotstool(arguments, out, err), 1);
    EXPECT_NE(err.str().find("ROOTS_OVERLAP"), std::string::npos) << err.str();
}

TEST_F(PlayersImport, RefusesASnapshotWithLinksOrWithoutPlayers)
{
    std::error_code error;
    disk::create_symlink("frodo.20.1.42.1700000000.0", root / "lib/players/F-J/link", error);
    if (!error) {
        const Outcome linked = run({ "--accept-held", "1" });
        EXPECT_EQ(linked.code, 1);
        EXPECT_NE(linked.report.find("file=players/F-J/link reason=LINK_OR_SPECIAL_FILE"),
            std::string::npos)
            << linked.report;
    }

    disk::rename(root / "lib/players", root / "lib/elsewhere", error);
    ASSERT_FALSE(error) << error.message();
    const Outcome missing = run();
    EXPECT_EQ(missing.code, 1);
    EXPECT_NE(missing.report.find("REQUIRED_SOURCE_DIRECTORY_MISSING"), std::string::npos);
}

TEST_F(PlayersImport, PublishesWithoutAFolderOnlyOnceItsAbsenceIsConfirmed)
{
    // One folder to leave out, and what the confirmed run must still publish.
    struct FolderCase {
        std::string folder; // Folder below lib that the copy lacks.
        std::string held; // Characters held, for --accept-held.
        std::string totals; // Part of the summary that shows what the folder's loss did.
        std::size_t files = 0; // Files published.
    };
    const std::vector<FolderCase> cases {
        { "accounts", "1", "files=4 accounts=0 vaults=0 owned=0 unclaimed=1 ", 4 },
        // The damaged object file is gone too, so its owner is no longer held.
        { "plrobjs", "0", "files=9 accounts=1 vaults=0 owned=0 unclaimed=2 staff_only=0 without_inventory=2 without_history=1 ", 9 },
        { "exploits", "1", "files=5 accounts=1 vaults=0 owned=0 unclaimed=1 staff_only=0 without_inventory=1 without_history=1 ", 5 },
        { "accounts/P-T", "1", "files=4 accounts=0 vaults=0 owned=0 unclaimed=1 ", 4 },
        { "accounts/ZZZ", "1", "files=5 accounts=1 ", 5 },
        { "plrobjs/A-E", "0", "without_inventory=2 ", 9 },
        { "exploits/F-J", "1", "without_history=1 ", 5 },
    };
    for (const FolderCase& folder_case : cases) {
        SCOPED_TRACE(folder_case.folder);
        std::error_code error;
        const disk::path aside = root / "aside";
        disk::rename(root / "lib" / folder_case.folder, aside, error);
        ASSERT_FALSE(error) << error.message();
        const Outcome refused = run({ "--accept-held", folder_case.held });
        EXPECT_EQ(refused.code, 1);
        EXPECT_NE(refused.report.find("file=" + folder_case.folder + " reason=REQUIRED_SOURCE_DIRECTORY_MISSING"),
            std::string::npos)
            << refused.report;
        EXPECT_TRUE(files("result").empty());

        const Outcome confirmed
            = run({ "--accept-held", folder_case.held, "--without", folder_case.folder });
        EXPECT_EQ(confirmed.code, 0) << confirmed.report;
        EXPECT_NE(confirmed.summary.find(folder_case.totals), std::string::npos) << confirmed.summary;
        const std::map<std::string, std::string> published = files("result");
        EXPECT_EQ(published.size(), folder_case.files);
        EXPECT_EQ(published.count("result/unclaimed/F-J/frodo.character.json"), 1u);
        disk::rename(aside, root / "lib" / folder_case.folder, error);
        ASSERT_FALSE(error) << error.message();
        renew_result();
    }
}

TEST_F(PlayersImport, NamesEveryMissingLetterFolderAtOnce)
{
    const std::vector<std::string> missing {
        "accounts/P-T", "players/U-Z", "plrobjs/K-O", "plrobjs/F-J", "exploits/A-E"
    };
    for (const std::string& folder : missing) {
        remove_folder(folder);
    }
    // Nothing reads the folders for deleted characters.
    remove_folder("players/ZZZ");
    remove_folder("plrobjs/ZZZ");
    remove_folder("exploits/ZZZ");

    const Outcome refused = run({ "--without", "plrobjs/K-O" });
    EXPECT_EQ(refused.code, 1);
    EXPECT_TRUE(files("result").empty());
    for (const std::string& folder : missing) {
        const std::string line = "ERROR source players file=" + folder + " reason=REQUIRED_SOURCE_DIRECTORY_MISSING\n";
        EXPECT_EQ(refused.report.find(line) == std::string::npos, folder == "plrobjs/K-O")
            << folder << '\n'
            << refused.report;
    }
    EXPECT_NE(refused.summary.find(" errors=4 "), std::string::npos) << refused.summary;
}

TEST_F(PlayersImport, TakesOneFlagForEachFolderThatMayBeMissing)
{
    for (const std::string folder : { "accounts", "accounts/P-T", "exploits/U-Z" }) {
        const Outcome present = run({ "--without", folder });
        EXPECT_EQ(present.code, 1);
        EXPECT_NE(present.report.find("file=" + folder + " reason=CONFIRMED_ABSENT_DIRECTORY_EXISTS"),
            std::string::npos)
            << present.report;
    }

    // players/ is never optional, and the folders for deleted characters are never needed.
    for (const std::string folder : { "players", "players/A-E", "plrobjs/ZZZ", "accounts/", "accounts/A-F", "accounts/P-T/x", "legacy_archive" }) {
        EXPECT_EQ(run({ "--without", folder }).code, 2) << folder;
    }
    EXPECT_EQ(run({ "--without", "accounts", "--without", "accounts" }).code, 2);
    EXPECT_EQ(run({ "--without", "accounts/P-T", "--without", "accounts/P-T" }).code, 2);
}

TEST_F(PlayersImport, RefusesAnAccountFolderThatHoldsNoFiles)
{
    const std::string folder = "accounts/K-O/owner@example.com";
    std::error_code error;
    const std::vector<std::string> empty_folders { folder, folder + "/old" };
    for (const std::string& empty : empty_folders) {
        ASSERT_TRUE(disk::create_directories(root / "lib" / empty, error)) << error.message();
        const Outcome refused = run({ "--accept-held", "1" });
        EXPECT_EQ(refused.code, 1);
        EXPECT_NE(refused.report.find("ERROR validate players file=" + empty + "/ reason=MISSING_ACCOUNT"),
            std::string::npos)
            << refused.report;
        EXPECT_TRUE(files("result").empty());
    }

    remove_folder(folder);
    EXPECT_EQ(run({ "--accept-held", "1" }).code, 0);
}

TEST_F(PlayersImport, PublishesAnAccountsCharacterAndNamesWhatARescueLost)
{
    write("accounts/P-T/tester@example.com/account.json",
        R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":["frodo"]})");
    // A rent record with no objects and its end marker, cut off before the board points.
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    std::string cut_off(RENT_HEADER_SIZE + OBJECT_SIZE, '\0');
    cut_off[RENT_HEADER_SIZE] = static_cast<char>(-17); // The end marker's item number.
    cut_off[RENT_HEADER_SIZE + 1] = static_cast<char>(-1);
    write("plrobjs/F-J/frodo.obj", cut_off);

    const Outcome outcome = run({ "--accept-held", "1" });
    EXPECT_EQ(outcome.code, 0) << outcome.report;
    EXPECT_NE(outcome.report.find("RESCUED players file=plrobjs/F-J/frodo.obj lost=board_points,aliases,followers\n"),
        std::string::npos)
        << outcome.report;
    EXPECT_NE(outcome.summary.find(" owned=1 unclaimed=0 "), std::string::npos) << outcome.summary;
    EXPECT_NE(outcome.summary.find(" rescued=1 "), std::string::npos) << outcome.summary;
    const std::string folder = "result/accounts/P-T/tester@example.com/";
    const std::map<std::string, std::string> published = files("result");
    EXPECT_EQ(published.size(), 4u);
    for (const std::string file : { "account.json", "frodo.character.json", "frodo.objects.json", "frodo.exploits.json" }) {
        EXPECT_EQ(published.count(folder + file), 1u) << file;
    }
}

TEST_F(PlayersImport, HoldsCharactersWhoseFoldersDifferOnlyInCaseBeforePublishing)
{
    write("accounts/P-T/tester@example.com/account.json",
        R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":["frodo","sam"],)"
        R"("character_links":[{"character_name":"frodo","object_path":"Old/frodo.objects.json"},)"
        R"({"character_name":"sam","object_path":"old/sam.objects.json"}]})");
    write("players/P-T/sam.20.1.44.1700000000.0", player_text("Sam", 44));
    const Outcome refused = run({ "--accept-held", "1" });
    EXPECT_EQ(refused.code, 1);
    EXPECT_TRUE(files("result").empty());
    for (const std::string line : { "HELD players file=players/F-J/frodo.20.1.42.1700000000.0 character=frodo reason=UNPORTABLE_NAME\n",
             "HELD players file=players/P-T/sam.20.1.44.1700000000.0 character=sam reason=UNPORTABLE_NAME\n" }) {
        EXPECT_NE(refused.report.find(line), std::string::npos) << refused.report;
    }

    const Outcome accepted = run({ "--accept-held", "3" });
    EXPECT_EQ(accepted.code, 0) << accepted.report;
}

TEST_F(PlayersImport, HoldsAnAccountsCharacterWhoseObjectFileIsGoneFromTheCopy)
{
    const std::string folder = "accounts/P-T/tester@example.com/";
    rots::persistence_dto::CharacterRecord record;
    record.name = "Sam";
    record.persistent_id = rots::domain_ids::PersistentId { 44u };
    const rots::persistence_codec::Result<std::string> character = rots::persistence_codec::encode_character(record);
    ASSERT_TRUE(character);
    write(folder + "account.json",
        R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":["sam"]})");
    write(folder + "sam.character.json", *character.value());
    write(folder + "sam.exploits.json", R"({"version":1,"records":[]})");
    const std::string held = "HELD players file=" + folder + "sam.character.json character=sam reason=MISSING_INVENTORY\n";
    const Outcome refused = run({ "--accept-held", "1" });
    EXPECT_EQ(refused.code, 1);
    EXPECT_NE(refused.report.find(held), std::string::npos) << refused.report;
    EXPECT_TRUE(files("result").empty());

    // The folder for legacy object files says nothing about a file in the account's folder.
    remove_folder("plrobjs");
    const Outcome without_folder = run({ "--without", "plrobjs" });
    EXPECT_EQ(without_folder.code, 1);
    EXPECT_NE(without_folder.report.find(held), std::string::npos) << without_folder.report;
}

TEST_F(PlayersImport, RefusesADestinationOthersCanRead)
{
    std::error_code error;
    disk::permissions(root / "result", disk::perms::group_read, disk::perm_options::add, error);
    ASSERT_FALSE(error) << error.message();
    const Outcome outcome = run({ "--accept-held", "1" });
    EXPECT_EQ(outcome.code, 1);
    EXPECT_NE(outcome.report.find("ERROR destination players reason=PRIVATE_DIRECTORY_REQUIRED"),
        std::string::npos)
        << outcome.report;
    EXPECT_TRUE(files("result").empty());
}

// Adds accounts whose files take the run far longer to publish than a watching thread needs to
// react to the first one.
constexpr int WATCHED_ACCOUNTS = 400;
// A busy machine can still delay that thread until the run has checked its result or is over. Then
// the run is repeated.
constexpr int MOST_RUNS = 5;

// Changes the disk from another thread while the import publishes, because the command offers no
// call between publishing and checking its result.
class InterferedPlayersImport : public PlayersImport {
protected:
    void SetUp() override
    {
        PlayersImport::SetUp();
        for (int index = 0; index < WATCHED_ACCOUNTS; ++index) {
            const std::string name = "account" + std::to_string(index);
            write("accounts/A-E/" + name + "@example.com/account.json",
                R"({"version":1,"account_name":")" + name + R"(","normalized_email":")" + name
                    + R"(@example.com","characters":[]})");
        }
    }

    // Runs the import. Once the run has made path in the destination, another thread calls
    // interfere, which changes the disk and returns whether it could. That thread does nothing once
    // the run is over, and checks nothing itself. Returns the first run that noticed the change, or
    // the last one.
    Outcome run_while(const std::string& path, const std::function<bool()>& interfere)
    {
        Outcome outcome;
        for (int attempt = 0; attempt < MOST_RUNS; ++attempt) {
            renew_result();
            std::atomic<bool> finished { false };
            // The thread writes these two. They are read after it has ended.
            bool interfered = false;
            bool changed = false;
            std::thread other([&]() -> void {
                std::error_code error;
                bool started = false;
                while (!started && !finished) {
                    started = disk::exists(root / "result" / path, error);
                    std::this_thread::yield();
                }

                if (!finished) {
                    interfered = true;
                    changed = interfere();
                }
            });
            outcome = run({ "--accept-held", "1" });
            finished = true;
            other.join();
            EXPECT_EQ(changed, interfered) << "The other thread could not change the disk.";
            if (outcome.code != 0) {
                break;
            }
        }
        return outcome;
    }

    // Replaces a file's contents. Returns false when it cannot.
    static bool replace(const disk::path& file, std::string_view contents)
    {
        std::ofstream output(file, std::ios::binary);
        output << contents;
        output.close();
        return output.good();
    }

    // The first folder made in the destination, once the whole snapshot has been read and before
    // any file is published.
    static constexpr char FIRST_FOLDER[] = "accounts";
    // The plan publishes its files in the order of their names.
    static constexpr char FIRST_PUBLISHED[] = "accounts/A-E/account0@example.com/account.json";
};

TEST_F(InterferedPlayersImport, ReportsASnapshotThatChangedDuringTheRun)
{
    int change = 0; // Makes every repeated run see a change of its own.
    const Outcome outcome = run_while(FIRST_FOLDER, [this, &change]() -> bool {
        ++change;
        const std::string name = "deleted-" + std::to_string(change);
        return replace(root / "lib/players/ZZZ" / name, "deleted");
    });
    EXPECT_EQ(outcome.code, 6) << outcome.report;
    EXPECT_NE(outcome.report.find("ERROR verify players reason=SNAPSHOT_CHANGED"), std::string::npos)
        << outcome.report;
    EXPECT_NE(outcome.summary.find("publication=complete cleanup=clean verification=failed"),
        std::string::npos)
        << outcome.summary;
}

TEST_F(InterferedPlayersImport, ReportsAPublishedFileThatDoesNotMatchThePlan)
{
    const Outcome outcome = run_while(FIRST_PUBLISHED,
        [this]() -> bool { return replace(root / "result" / FIRST_PUBLISHED, "{}"); });
    EXPECT_EQ(outcome.code, 6) << outcome.report;
    EXPECT_NE(outcome.report.find("ERROR verify players reason=BYTE_MISMATCH"), std::string::npos)
        << outcome.report;
}

TEST_F(InterferedPlayersImport, ReportsAFileOrFolderThePlanDoesNotName)
{
    const Outcome extra_file = run_while(FIRST_FOLDER,
        [this]() -> bool { return replace(root / "result/accounts/extra", "extra"); });
    EXPECT_EQ(extra_file.code, 6) << extra_file.report;
    EXPECT_NE(extra_file.report.find("ERROR verify players reason=UNEXPECTED_ARTIFACT"), std::string::npos)
        << extra_file.report;

    const Outcome extra_folder = run_while(FIRST_FOLDER, [this]() -> bool {
        std::error_code error;
        return disk::create_directory(root / "result/accounts/extra", error);
    });
    EXPECT_EQ(extra_folder.code, 6) << extra_folder.report;
    EXPECT_NE(extra_folder.report.find("ERROR verify players reason=UNEXPECTED_ARTIFACT"), std::string::npos)
        << extra_folder.report;
}

TEST_F(PlayersImport, RefusesAPlayerFileOverTheSizeLimit)
{
    write("players/A-E/bob", "");
    std::error_code error;
    disk::resize_file(root / "lib/players/A-E/bob", PlayerSnapshotReader::MAX_FILE_BYTES + 1, error);
    ASSERT_FALSE(error) << error.message();
    const Outcome outcome = run({ "--accept-held", "1" });
    EXPECT_EQ(outcome.code, 1);
    EXPECT_NE(outcome.report.find("ERROR source players file=players/A-E/bob reason=FILE_TOO_LARGE"),
        std::string::npos)
        << outcome.report;
}

TEST_F(PlayersImport, PassesOverAHiddenFileOverTheSizeLimit)
{
    const std::string hidden_file = "accounts/P-T/.trash/backup.tar";
    write(hidden_file, "");
    std::error_code error;
    disk::resize_file(root / "lib" / hidden_file, PlayerSnapshotReader::MAX_FILE_BYTES + 1, error);
    ASSERT_FALSE(error) << error.message();
    const Outcome outcome = run({ "--accept-held", "1" });
    EXPECT_EQ(outcome.code, 0) << outcome.report;
    EXPECT_NE(outcome.summary.find(" unrelated=1\n"), std::string::npos) << outcome.summary;
}

TEST_F(PlayersImport, ReportsBadUsageAndAnUnconfirmedProducer)
{
    EXPECT_EQ(run({ "--accept-held" }).code, 2);
    EXPECT_EQ(run({ "--accept-held", "one" }).code, 2);
    EXPECT_EQ(run({ "--accept-held", "-1" }).code, 2);
    EXPECT_EQ(run({ "--accept-held", "1", "--accept-held", "1" }).code, 2);
    EXPECT_EQ(run({ "--unknown", "1" }).code, 2);

    std::ostringstream out;
    std::ostringstream err;
    const std::vector<std::string> arguments { "players", "import", "--source",
        (root / "lib").string(), "--destination", (root / "result").string() };
    EXPECT_EQ(run_rotstool(arguments, out, err), 1);
    EXPECT_NE(err.str().find("CONFIRM_PRODUCER"), std::string::npos);
}

TEST_F(PlayersImport, ReaderNoticesAnyChangeToTheSnapshot)
{
    PlayerSnapshotReader reader(root / "lib");
    std::vector<SnapshotFile> snapshot;
    ASSERT_TRUE(reader.read(snapshot));
    std::vector<std::string> unread;
    std::size_t read = 0;
    for (const SnapshotFile& file : snapshot) {
        if (file.bytes.empty() && file.key.back() != '/') {
            unread.push_back(file.key);
        }
        read += !file.bytes.empty();
    }
    EXPECT_EQ(unread, std::vector<std::string> { "players/ZZZ/gone" });
    EXPECT_EQ(read, 5u);
    EXPECT_TRUE(reader.still_holds(snapshot));

    write("plrobjs/A-E/bilbo.obj", "Damaged");
    EXPECT_FALSE(reader.still_holds(snapshot));
    ASSERT_EQ(reader.problems().size(), 1u);
    EXPECT_EQ(reader.problems().front().file, disk::path("plrobjs/A-E/bilbo.obj"));

    write("plrobjs/A-E/bilbo.obj", "damaged");
    EXPECT_TRUE(reader.still_holds(snapshot));
    EXPECT_TRUE(reader.problems().empty());
    std::error_code error;
    ASSERT_TRUE(disk::create_directory(root / "lib/accounts/A-E/new@example.com", error));
    EXPECT_FALSE(reader.still_holds(snapshot));
    remove_folder("accounts/A-E/new@example.com");
    write("exploits/A-E/new.exploits", "");
    EXPECT_FALSE(reader.still_holds(snapshot));
}

TEST_F(PlayersImport, ReaderTellsAnUnreadableFolderFromAConfirmedMissingOne)
{
    // Without search permission the folders below can be neither seen nor ruled out.
    std::error_code error;
    disk::permissions(root / "lib", disk::perms::owner_read, error);
    ASSERT_FALSE(error) << error.message();
    const disk::file_status below = disk::symlink_status(root / "lib" / "accounts", error);
    const bool enforced = below.type() == disk::file_type::none;
    PlayerSnapshotReader reader(root / "lib", { "accounts" });
    std::vector<SnapshotFile> snapshot;
    const bool readable = reader.read(snapshot);
    const std::vector<PlayerSnapshotReader::Problem> problems = reader.problems();
    disk::permissions(root / "lib", disk::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    if (!enforced) {
        GTEST_SKIP() << "This user or system ignores directory permissions";
    }

    EXPECT_FALSE(readable);
    ASSERT_FALSE(problems.empty());
    const PlayerSnapshotReader::Problem& problem = problems.front();
    EXPECT_EQ(problem.reason, "UNREADABLE_ENTRY");
    EXPECT_EQ(problem.file, disk::path("accounts"));
    EXPECT_NE(problem.system, 0);
}

TEST(PlayerImportReport, EscapesHostileNamesAndSurvivesABrokenStream)
{
    PlayerImportReport report;
    rots::storage_fs::PlayerImportPlan plan;
    plan.held.push_back({ 1, rots::storage_fs::HoldReason::UNEXPECTED_FILE });
    report.describe(plan, { { "players/A-E/x\nERROR forged\x1b", "" } });
    std::ostringstream out;
    std::ostringstream err;
    report.print(1, out, err);
    EXPECT_NE(err.str().find("file=players/A-E/x\\x0aERROR\\x20forged\\x1b reason="),
        std::string::npos)
        << err.str();

    std::ostringstream broken;
    broken.setstate(std::ios::badbit);
    std::ostringstream summary;
    report.print(1, summary, broken);
    EXPECT_NE(summary.str().find("exit=1 publication=none"), std::string::npos);
}

// Counts the lines of text that start with prefix.
int count_lines(const std::string& text, const std::string& prefix)
{
    std::istringstream stream(text);
    std::string line;
    int count = 0;
    while (std::getline(stream, line)) {
        if (line.rfind(prefix, 0) == 0) {
            ++count;
        }
    }
    return count;
}

TEST(PlayerImportReport, ShowsTheVerificationFailureAfterManyCleanupFailures)
{
    PlayerImportReport report;
    report.enter(Phase::COMMIT);
    const rots::storage_fs::FileIssue cleanup { rots::storage_fs::FileScope::SINGLE, 0, "remove",
        rots::storage_ports::StoreError::CLEANUP_FAILED, 0 };
    for (int issue_index = 0; issue_index < 25; ++issue_index) {
        report.record(cleanup);
    }
    report.enter(Phase::VERIFY);
    report.reject("BYTE_MISMATCH");

    std::ostringstream out;
    std::ostringstream err;
    report.print(publication_exit::UNVERIFIED_CLEANUP, out, err);
    EXPECT_EQ(count_lines(err.str(), "ERROR verify players reason=BYTE_MISMATCH"), 1) << err.str();
    EXPECT_EQ(count_lines(err.str(), "ERROR commit players operation=remove reason=CLEANUP_FAILED"), 21);
    EXPECT_NE(out.str().find(" errors=26 omitted=4\n"), std::string::npos) << out.str();
}

TEST(PlayerImportReport, ShowsTheFirstFailureOfEachPublicationStepOnceFull)
{
    using rots::storage_ports::StoreError;
    PlayerImportReport report;
    for (int problem_index = 0; problem_index < 20; ++problem_index) {
        report.reject("EARLIER_PROBLEM");
    }
    report.enter(Phase::COMMIT);
    const std::vector<std::pair<StoreError, std::string_view>> failures {
        { StoreError::IO_FAILURE, "first_commit" },
        { StoreError::IO_FAILURE, "second_commit" },
        { StoreError::RECOVERY_REQUIRED, "first_rollback" },
        { StoreError::RECOVERY_REQUIRED, "second_rollback" },
        { StoreError::CLEANUP_FAILED, "first_cleanup" },
        { StoreError::CLEANUP_FAILED, "second_cleanup" },
    };
    for (const std::pair<rots::storage_ports::StoreError, std::string_view>& failure : failures) {
        report.record({ rots::storage_fs::FileScope::SINGLE, 0, failure.second, failure.first, 0 });
    }
    report.enter(Phase::VERIFY);
    report.reject("FIRST_MISMATCH");
    report.reject("SECOND_MISMATCH");

    std::ostringstream out;
    std::ostringstream err;
    report.print(publication_exit::UNVERIFIED_CLEANUP, out, err);
    EXPECT_EQ(count_lines(err.str(), "ERROR source players reason=EARLIER_PROBLEM"), 20);
    std::size_t previous_position = 0;
    for (const std::string shown : { "first_commit", "first_rollback", "first_cleanup", "FIRST_MISMATCH" }) {
        const std::size_t position = err.str().find(shown);
        ASSERT_NE(position, std::string::npos) << shown;
        EXPECT_GT(position, previous_position) << shown << " is out of order";
        previous_position = position;
    }
    EXPECT_EQ(err.str().find("second_"), std::string::npos) << err.str();
    EXPECT_EQ(err.str().find("SECOND_"), std::string::npos) << err.str();
    EXPECT_NE(out.str().find(" errors=28 omitted=4\n"), std::string::npos) << out.str();
}

TEST(PlayerImportReport, KeepsAnOpenOrStageFailureInTheCommitPlaceOnceFull)
{
    for (const Phase phase : { Phase::OPEN, Phase::STAGE }) {
        PlayerImportReport report;
        for (int problem_index = 0; problem_index < 20; ++problem_index) {
            report.reject("EARLIER_PROBLEM");
        }
        report.reject("LATER_PROBLEM");
        report.enter(phase);
        report.reject("FIRST_REFUSAL");
        report.enter(Phase::COMMIT);
        report.reject("SECOND_REFUSAL");

        std::ostringstream out;
        std::ostringstream err;
        report.print(publication_exit::REFUSED, out, err);
        const std::string details = err.str();
        EXPECT_NE(details.find("reason=FIRST_REFUSAL"), std::string::npos) << details;
        EXPECT_EQ(details.find("SECOND_REFUSAL"), std::string::npos) << details;
        EXPECT_EQ(details.find("LATER_PROBLEM"), std::string::npos) << details;
        EXPECT_NE(out.str().find(" errors=23 omitted=2\n"), std::string::npos) << out.str();
    }
}
} // namespace
