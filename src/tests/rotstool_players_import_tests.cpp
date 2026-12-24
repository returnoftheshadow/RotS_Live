#include "../storage_fs/tests/storage_fixture.h"
#include "player_import_report.h"
#include "player_snapshot_reader.h"
#include "rots/account_domain/sha512_crypt_hasher.h"
#include "rots/persistence_codec/player_codec.h"
#include "rotstool_command.h"
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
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
        write("players/F-J/frodo.20.1.42.1700000000.0", player_text("Frodo", 42));
        write("players/A-E/bilbo.20.1.43.1700000000.0", player_text("Bilbo", 43));
        write("plrobjs/A-E/bilbo.obj", "damaged");
        write("players/ZZZ/gone", "deleted");
        write("exploits/F-J/frodo.exploits", std::string(80, '\0'));
        write("accounts/P-T/tester@example.com/account.json",
            R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":[]})");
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

TEST_F(PlayersImport, NeedsConfirmationForEveryFolderTheCopyLeavesOut)
{
    for (const std::string folder : { "accounts", "plrobjs", "exploits" }) {
        std::error_code error;
        const disk::path aside = root / ("aside-" + folder);
        disk::rename(root / "lib" / folder, aside, error);
        ASSERT_FALSE(error) << error.message();
        const Outcome refused = run({ "--accept-held", "1" });
        EXPECT_EQ(refused.code, 1);
        EXPECT_NE(refused.report.find(
                      "file=" + folder + " reason=REQUIRED_SOURCE_DIRECTORY_MISSING"),
            std::string::npos)
            << refused.report;
        const Outcome confirmed = run({ "--without", folder });
        EXPECT_NE(confirmed.summary.find(" unclaimed="), std::string::npos) << confirmed.report;
        EXPECT_EQ(confirmed.report.find("DIRECTORY"), std::string::npos) << confirmed.report;
        if (folder == "plrobjs") {
            EXPECT_EQ(confirmed.code, 0) << confirmed.report;
            EXPECT_NE(confirmed.summary.find("without_inventory=2 "), std::string::npos);
        }
        disk::rename(aside, root / "lib" / folder, error);
        ASSERT_FALSE(error) << error.message();
        disk::remove_all(root / "result", error);
        ASSERT_TRUE(disk::create_directory(root / "result", error));
        disk::permissions(root / "result", disk::perms::owner_all, error);
    }

    const Outcome present = run({ "--without", "accounts" });
    EXPECT_EQ(present.code, 1);
    EXPECT_NE(present.report.find("CONFIRMED_ABSENT_DIRECTORY_EXISTS"), std::string::npos);
    EXPECT_EQ(run({ "--without", "players" }).code, 2);
    EXPECT_EQ(run({ "--without", "accounts", "--without", "accounts" }).code, 2);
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
    ASSERT_EQ(snapshot.size(), 6u);
    EXPECT_TRUE(snapshot.back().bytes == "damaged");
    for (const SnapshotFile& file : snapshot) {
        EXPECT_EQ(file.bytes.empty(), file.key == "players/ZZZ/gone") << file.key;
    }
    EXPECT_TRUE(reader.still_holds(snapshot));

    write("plrobjs/A-E/bilbo.obj", "Damaged");
    EXPECT_FALSE(reader.still_holds(snapshot));
    EXPECT_EQ(reader.problem().file, disk::path("plrobjs/A-E/bilbo.obj"));

    write("plrobjs/A-E/bilbo.obj", "damaged");
    EXPECT_TRUE(reader.still_holds(snapshot));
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
    const PlayerSnapshotReader::Problem problem = reader.problem();
    disk::permissions(root / "lib", disk::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    if (!enforced) {
        GTEST_SKIP() << "This user or system ignores directory permissions";
    }

    EXPECT_FALSE(readable);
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
