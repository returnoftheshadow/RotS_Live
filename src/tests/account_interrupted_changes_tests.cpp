#include "../account_interrupted_changes.h"

#include "../account_management.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr char ACCOUNT_NAME[] = "acct";
// Any fixed time will do.
constexpr long CREATED_AT = 1700010200;
// The endings of the three files a character has in its account's folder.
const std::vector<std::string> FILE_ENDINGS { ".character.json", ".objects.json", ".exploits.json" };

// An account with one character, legolas, whose three files hold known text. The tests leave the
// folder as a server stopped at some step would, then settle it.
class InterruptedAccountChanges : public ::testing::Test {
protected:
    void SetUp() override
    {
        std::string error_message;
        ASSERT_TRUE(account::create_account(".", ACCOUNT_NAME, "player@example.com", "ValidPass1", CREATED_AT, nullptr, &error_message))
            << error_message;
        ASSERT_TRUE(account::admin_link_character(".", ACCOUNT_NAME, "legolas", CREATED_AT, nullptr, &error_message))
            << error_message;
        folder = fs::path(account::account_character_player_path(".", ACCOUNT_NAME, "legolas")).parent_path();
        write_character("legolas", "his own");
    }

    // The account as it is saved now.
    static account::AccountData saved_account()
    {
        account::AccountData account_data;
        std::string error_message;
        EXPECT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &account_data, &error_message)) << error_message;
        return account_data;
    }

    static std::vector<account::SettledChange> settle()
    {
        return account::settle_interrupted_changes(".", saved_account());
    }

    // Writes the three files of character_name, each holding text and the file's ending.
    void write_character(const std::string& character_name, const std::string& text)
    {
        for (const std::string& ending : FILE_ENDINGS) {
            std::ofstream(folder / (character_name + ending)) << text << ending;
        }
    }

    // Whether character_name has all three files as write_character wrote them.
    bool has_character(const std::string& character_name, const std::string& text)
    {
        return std::all_of(FILE_ENDINGS.begin(), FILE_ENDINGS.end(), [&](const std::string& ending) -> bool {
            return contents(character_name + ending) == text + ending;
        });
    }

    std::string contents(const std::string& file_name)
    {
        std::ifstream file(folder / file_name);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    void move(const std::string& from, const std::string& to)
    {
        std::error_code error;
        fs::rename(folder / from, folder / to, error);
        ASSERT_FALSE(error) << from << ": " << error.message();
    }

    // The names of the files in the account's folder, sorted.
    std::vector<std::string> files()
    {
        std::vector<std::string> names;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder)) {
            names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    // Records a rename of legolas to gimli and moves the first moved_files of his files.
    void stop_during_rename(std::size_t moved_files)
    {
        std::string error_message;
        ASSERT_TRUE(account::record_rename_started(".", saved_account(), "legolas", "gimli", &error_message)) << error_message;
        for (std::size_t index = 0; index < moved_files; ++index) {
            move("legolas" + FILE_ENDINGS[index], "gimli" + FILE_ENDINGS[index]);
        }
    }

    // Sets aside the first moved_files of legolas's files, as a deletion does.
    void stop_during_delete(std::size_t moved_files)
    {
        for (std::size_t index = 0; index < moved_files; ++index) {
            move("legolas" + FILE_ENDINGS[index], "legolas" + FILE_ENDINGS[index] + account::DELETE_PENDING_SUFFIX);
        }
    }

    // The files of an account with nothing left over.
    const std::vector<std::string> whole_account { "account.json", "legolas.character.json",
        "legolas.exploits.json", "legolas.objects.json" };
    // The test's own directory, the working directory while it runs.
    rots_tests::TemporaryWorkingDirectory working_directory;
    // The account's folder.
    fs::path folder;
};

} // namespace

TEST_F(InterruptedAccountChanges, AWholeAccountNeedsNothing)
{
    EXPECT_TRUE(settle().empty());

    EXPECT_EQ(files(), whole_account);
}

TEST_F(InterruptedAccountChanges, ARenameStoppedAtAnyFileIsUndone)
{
    for (std::size_t moved_files = 0; moved_files <= FILE_ENDINGS.size(); ++moved_files) {
        SCOPED_TRACE(moved_files);
        stop_during_rename(moved_files);

        const std::vector<account::SettledChange> changes = settle();

        EXPECT_TRUE(has_character("legolas", "his own"));
        EXPECT_EQ(files(), whole_account);
        // A rename that had moved nothing is no news to anyone.
        ASSERT_EQ(changes.size(), moved_files == 0 ? 0u : 1u);
        if (moved_files > 0) {
            EXPECT_TRUE(changes.front().settled);
            EXPECT_EQ(changes.front().character_name, "legolas");
            EXPECT_NE(changes.front().description.find("renaming legolas to gimli"), std::string::npos)
                << changes.front().description;
        }
    }
}

TEST_F(InterruptedAccountChanges, ARenameTheAccountHoldsStands)
{
    std::string error_message;
    ASSERT_TRUE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::record_rename_started(".", saved_account(), "legolas", "gimli", &error_message)) << error_message;

    EXPECT_TRUE(settle().empty());

    EXPECT_TRUE(has_character("gimli", "his own"));
    EXPECT_EQ(files().size(), whole_account.size());
}

TEST_F(InterruptedAccountChanges, AnUndoneRenameNeverReplacesAFile)
{
    stop_during_rename(FILE_ENDINGS.size());
    write_character("legolas", "someone else's");
    const std::vector<std::string> files_before = files();

    const std::vector<account::SettledChange> changes = settle();

    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FALSE(changes.front().settled);
    EXPECT_TRUE(has_character("legolas", "someone else's"));
    EXPECT_TRUE(has_character("gimli", "his own"));
    EXPECT_EQ(files(), files_before) << "the record must stay for the next try";
}

TEST_F(InterruptedAccountChanges, ARenameRecordWithAnUnsafeNameMovesNothing)
{
    stop_during_rename(0);
    std::ofstream(folder / "character-rename.pending") << "legolas\n../outside\n";

    const std::vector<account::SettledChange> changes = settle();

    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FALSE(changes.front().settled);
    EXPECT_TRUE(has_character("legolas", "his own"));
}

TEST_F(InterruptedAccountChanges, ADeleteStoppedAtAnyFileIsUndone)
{
    for (std::size_t moved_files = 1; moved_files <= FILE_ENDINGS.size(); ++moved_files) {
        SCOPED_TRACE(moved_files);
        stop_during_delete(moved_files);

        const std::vector<account::SettledChange> changes = settle();

        EXPECT_TRUE(has_character("legolas", "his own"));
        EXPECT_EQ(files(), whole_account);
        ASSERT_EQ(changes.size(), 1u);
        EXPECT_TRUE(changes.front().settled);
        EXPECT_NE(changes.front().description.find("deleting legolas"), std::string::npos) << changes.front().description;
    }
}

TEST_F(InterruptedAccountChanges, ADeleteTheAccountHoldsIsFinished)
{
    std::string error_message;
    ASSERT_TRUE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "legolas", CREATED_AT, nullptr, &error_message))
        << error_message;
    write_character("legolas", "his own");
    stop_during_delete(FILE_ENDINGS.size());

    const std::vector<account::SettledChange> changes = settle();

    ASSERT_EQ(changes.size(), 1u) << "one deletion, however many files it left";
    EXPECT_TRUE(changes.front().settled);
    EXPECT_EQ(files(), std::vector<std::string> { "account.json" });
}

TEST_F(InterruptedAccountChanges, ACharacterWithItsOwnFileNeverGetsAnOlderOnesObjects)
{
    stop_during_delete(FILE_ENDINGS.size());
    std::ofstream(folder / "legolas.character.json") << "a new legolas";

    EXPECT_TRUE(settle().empty());

    EXPECT_EQ(contents("legolas.character.json"), "a new legolas");
    EXPECT_EQ(contents("legolas.objects.json"), "");
}

TEST_F(InterruptedAccountChanges, ACharacterWhoseObjectsCannotBePutBackStaysOut)
{
    stop_during_delete(FILE_ENDINGS.size());
    std::ofstream(folder / "legolas.objects.json") << "someone else's";

    const std::vector<account::SettledChange> changes = settle();

    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FALSE(changes.front().settled);
    EXPECT_EQ(contents("legolas.objects.json"), "someone else's");
    EXPECT_EQ(contents("legolas.character.json"), "") << "with it back, he would play with the wrong objects";
    EXPECT_NE(contents("legolas.character.json.delete-pending"), "");
}

TEST_F(InterruptedAccountChanges, ObjectsInAFolderOfTheirOwnArePutBackAndCleanedUpToo)
{
    account::AccountData account_data = saved_account();
    ASSERT_EQ(account_data.character_links.size(), 1u);
    account_data.character_links.front().object_path = "old/legolas.objects.json";
    std::error_code error;
    fs::create_directory(folder / "old", error);
    ASSERT_FALSE(error) << error.message();
    stop_during_delete(1);
    move("legolas.objects.json", "old/legolas.objects.json.delete-pending");

    const std::vector<account::SettledChange> put_back = account::settle_interrupted_changes(".", account_data);

    ASSERT_EQ(put_back.size(), 1u);
    EXPECT_TRUE(put_back.front().settled);
    EXPECT_EQ(contents("old/legolas.objects.json"), "his own.objects.json");

    move("old/legolas.objects.json", "old/legolas.objects.json.delete-pending");
    account_data.characters.clear();
    account_data.character_links.clear();

    const std::vector<account::SettledChange> cleaned_up = account::settle_interrupted_changes(".", account_data);

    EXPECT_EQ(cleaned_up.size(), 1u);
    EXPECT_TRUE(fs::is_empty(folder / "old", error)) << error.message();
}

TEST_F(InterruptedAccountChanges, AnUnsafeStoredPathIsNeverFollowed)
{
    account::AccountData account_data = saved_account();
    ASSERT_EQ(account_data.character_links.size(), 1u);
    account_data.character_links.front().object_path = "../legolas.objects.json";
    stop_during_delete(1);
    std::ofstream(folder.parent_path() / "legolas.objects.json.delete-pending") << "outside";

    const std::vector<account::SettledChange> changes = account::settle_interrupted_changes(".", account_data);

    std::error_code error;
    EXPECT_TRUE(fs::exists(folder.parent_path() / "legolas.objects.json.delete-pending", error)) << error.message();
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FALSE(changes.front().settled);
    EXPECT_NE(changes.front().description.find("outside its folder"), std::string::npos) << changes.front().description;
}

TEST_F(InterruptedAccountChanges, ARenameWithAnUnsafeStoredPathKeepsItsRecord)
{
    account::AccountData account_data = saved_account();
    ASSERT_EQ(account_data.character_links.size(), 1u);
    account_data.character_links.front().object_path = "../legolas.objects.json";
    stop_during_rename(1);
    const std::vector<std::string> files_before = files();

    const std::vector<account::SettledChange> changes = account::settle_interrupted_changes(".", account_data);

    ASSERT_EQ(changes.size(), 1u);
    EXPECT_FALSE(changes.front().settled);
    EXPECT_EQ(files(), files_before);
}

TEST_F(InterruptedAccountChanges, ARenamedOrDeletedCharacterLeavesNoObjectsToALaterOne)
{
    const std::string legolas_objects = account::legacy_object_file_path(".", "legolas");
    const std::string gimli_objects = account::legacy_object_file_path(".", "gimli");
    std::error_code error;
    for (const std::string& path : { legolas_objects, gimli_objects }) {
        fs::create_directories(fs::path(path).parent_path(), error);
        ASSERT_FALSE(error) << error.message();
    }
    std::string error_message;

    std::ofstream(legolas_objects) << "his bow";
    ASSERT_TRUE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message))
        << error_message;
    EXPECT_FALSE(fs::exists(legolas_objects, error));

    std::ofstream(gimli_objects) << "his bow";
    ASSERT_TRUE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "gimli", CREATED_AT, nullptr, &error_message)) << error_message;
    EXPECT_FALSE(fs::exists(gimli_objects, error));
}

TEST_F(InterruptedAccountChanges, ACharacterWithAnOldPlayerFileIsNeitherRenamedNorDeleted)
{
    // Without its account's entry, the old file would be a character of its own.
    std::error_code error;
    fs::create_directories("players/K-O", error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream("players/K-O/legolas.20.2.222.1700010000.0") << "old";
    std::string rename_error;
    std::string delete_error;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &rename_error));
    EXPECT_FALSE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "legolas", CREATED_AT, nullptr, &delete_error));

    EXPECT_NE(rename_error.find("legolas.20.2.222.1700010000.0"), std::string::npos) << rename_error;
    EXPECT_NE(delete_error.find("legolas.20.2.222.1700010000.0"), std::string::npos) << delete_error;
    EXPECT_TRUE(has_character("legolas", "his own"));
    EXPECT_EQ(files(), whole_account);
}

TEST_F(InterruptedAccountChanges, TwoOldPlayerFilesRefuseARenameAndADeleteToo)
{
    std::error_code error;
    fs::create_directories("players/K-O", error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream("players/K-O/legolas.20.2.222.1700010000.0") << "old";
    std::ofstream("players/K-O/legolas.21.2.222.1700020000.0") << "newer";
    std::string error_message;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message));
    EXPECT_NE(error_message, "");
    EXPECT_FALSE(account::admin_delete_linked_character(".", ACCOUNT_NAME, "legolas", CREATED_AT, nullptr, &error_message));
    EXPECT_NE(error_message, "");

    EXPECT_TRUE(has_character("legolas", "his own"));
    EXPECT_EQ(files(), whole_account);
}

TEST_F(InterruptedAccountChanges, ANameAnotherAccountHasIsRefusedEvenWithoutItsFiles)
{
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", "other", "other@example.com", "ValidPass1", CREATED_AT, nullptr, &error_message)) << error_message;
    ASSERT_TRUE(account::admin_link_character(".", "other", "gimli", CREATED_AT, nullptr, &error_message)) << error_message;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message));

    EXPECT_NE(error_message.find("Another account"), std::string::npos) << error_message;
    EXPECT_EQ(files(), whole_account);
}

TEST_F(InterruptedAccountChanges, ARenameLeavesNoRecordOfItself)
{
    std::string error_message;

    ASSERT_TRUE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message))
        << error_message;

    const std::vector<std::string> expected { "account.json", "gimli.character.json", "gimli.exploits.json", "gimli.objects.json" };
    EXPECT_EQ(files(), expected);
}

TEST_F(InterruptedAccountChanges, ARenameThatCannotBeSavedLeavesNoRecordOfItself)
{
    // A folder where the account's temporary file goes, which the save cannot open.
    std::error_code error;
    fs::create_directory(folder / "account.json.tmp", error);
    ASSERT_FALSE(error) << error.message();
    std::string error_message;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message));

    fs::remove(folder / "account.json.tmp", error);
    EXPECT_TRUE(has_character("legolas", "his own"));
    EXPECT_EQ(files(), whole_account);
}

TEST_F(InterruptedAccountChanges, ARenameThatCannotBeRecordedMovesNothing)
{
    // A folder where the record's temporary file goes.
    std::error_code error;
    fs::create_directory(folder / "character-rename.pending.tmp", error);
    ASSERT_FALSE(error) << error.message();
    std::string error_message;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "gimli", CREATED_AT, nullptr, &error_message));

    EXPECT_FALSE(error_message.empty());
    EXPECT_EQ(error_message.find("player@example.com"), std::string::npos) << error_message;
    EXPECT_TRUE(has_character("legolas", "his own"));
    EXPECT_TRUE(account::account_has_character(saved_account(), "legolas"));
}

TEST_F(InterruptedAccountChanges, ASecondRenameWaitsUntilTheFirstIsSettled)
{
    stop_during_rename(0);
    std::string error_message;

    EXPECT_FALSE(account::admin_rename_linked_character(".", ACCOUNT_NAME, "legolas", "boromir", CREATED_AT, nullptr, &error_message));

    EXPECT_NE(error_message.find("interrupted"), std::string::npos) << error_message;
    EXPECT_TRUE(has_character("legolas", "his own"));
}

TEST_F(InterruptedAccountChanges, RecordingARenameRefusesAnInvalidAccountStorageDirectory)
{
    // Pre-create the sentinel directory so an unguarded write would succeed.
    std::error_code error;
    fs::create_directories("accounts/__invalid_account__", error);
    ASSERT_TRUE(!error) << error.message();

    account::AccountData invalid_account;
    invalid_account.account_name = "broken-acct";
    std::string error_message;

    EXPECT_FALSE(account::record_rename_started(".", invalid_account, "legolas", "gimli", &error_message));

    EXPECT_NE(error_message.find("no resolvable storage key"), std::string::npos) << error_message;
    EXPECT_FALSE(fs::exists("accounts/__invalid_account__/character-rename.pending", error));
    EXPECT_FALSE(error) << error.message();
}
