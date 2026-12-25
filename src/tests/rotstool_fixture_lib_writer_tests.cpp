#include "fixture_lib_writer.h"

#include "account_management.h"
#include "profession_points.h"
#include "rotstool_fixture_files.h"
#include "spells.h"
#include "structs.h"
#include "temporary_working_directory.h"
#include "test_random_utils.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

// The email of the account most tests write; its directory is in the U-Z bucket.
constexpr const char* writer_email = "writer@example.com";

// The email of the account a test's second run writes; its directory is in the P-T bucket.
constexpr const char* second_email = "second@example.com";

// The time every test passes to the writer.
constexpr long fixture_now = 1700000000;

// The room every test character loads into.
constexpr int fixture_load_room = 1101;

// The fixture command writes a crash save with zero rent, no items and 22 unread boards.
constexpr std::string_view EMPTY_INVENTORY = R"({
  "version": 2,
  "rent": {
    "time": 0,
    "rentcode": 1,
    "net_cost_per_hour": 0,
    "gold": 0,
    "nitems": 0,
    "spare0": 0,
    "spare1": 0,
    "spare2": 0,
    "spare3": 0,
    "spare4": 0,
    "spare5": 0,
    "spare6": 0,
    "spare7": 0
  },
  "objects": [
  ],
  "board_points": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
  "aliases": [
  ],
  "followers": [
  ]
}
)";

// The fixture starts without a birth exploit, even when it levelled up.
constexpr std::string_view EMPTY_HISTORY = R"({
  "version": 1,
  "records": [
  ]
}
)";

// Returns the names of the entries directly inside directory.
std::set<std::string> entry_names_in(const std::filesystem::path& directory)
{
    std::set<std::string> names;
    std::error_code error;
    std::filesystem::directory_iterator entry(directory, error);
    const std::filesystem::directory_iterator end;
    while (!error && entry != end) {
        names.insert(entry->path().filename().string());
        entry.increment(error);
    }
    if (error) {
        names.insert("(listing failed: " + error.message() + ")");
    }
    return names;
}

// Returns whether path names an existing file or directory.
bool path_exists(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

// Returns a human female with a 70/20/0/60 split at the given level.
FixtureSpec::Character make_character(std::string_view name, int level)
{
    FixtureSpec::Character character;
    character.name = std::string(name);
    character.race = RACE_HUMAN;
    character.sex = SEX_FEMALE;
    std::string split_error;
    character.profession_points = ProfessionPoints::create({ 0, 70, 20, 0, 60 }, split_error);
    character.level = level;
    character.load_room = rots::domain_ids::RoomVnum { fixture_load_room };
    return character;
}

// Returns a spec for an account at email holding the given characters.
FixtureSpec make_spec(std::string_view email, std::vector<FixtureSpec::Character> characters)
{
    FixtureSpec spec;
    spec.email = std::string(email);
    spec.password = "Writer1pass";
    spec.characters = std::move(characters);
    return spec;
}

} // namespace

// Gives each test an empty temporary lib and restores the working directory after it.
class RotstoolFixtureLibWriter : public testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_FALSE(HasFailure()) << "Temporary caller directory unavailable";
        // Values another test queued for the wrapped number() would otherwise be used here.
        clear_test_random_values();

        std::error_code error;
        saved_working_directory = std::filesystem::current_path(error);
        ASSERT_FALSE(error) << error.message();
        std::filesystem::permissions(".", std::filesystem::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();

        // Keep the requested root distinct from the game's default relative "lib" directory.
        lib = saved_working_directory / "fixture-root";
        ASSERT_TRUE(std::filesystem::create_directory(lib, error)) << error.message();
    }

    void TearDown() override
    {
        if (!saved_working_directory.empty()) {
            std::error_code error;
            const std::filesystem::path after = std::filesystem::current_path(error);
            ASSERT_FALSE(error) << error.message();
            EXPECT_EQ(after, saved_working_directory);
            EXPECT_EQ(entry_names_in(saved_working_directory), std::set<std::string> { "fixture-root" });
        }
    }

    // Returns the directory the account for email has in the test lib.
    std::filesystem::path account_directory(std::string_view bucket, std::string_view email) const
    {
        return lib / "accounts" / bucket / email;
    }

    // Creates an empty legacy player entry named entry_name in players/<bucket> of the test lib.
    void add_legacy_player_entry(std::string_view bucket, std::string_view entry_name) const
    {
        const std::filesystem::path bucket_directory = lib / "players" / bucket;
        std::error_code error;
        std::filesystem::create_directories(bucket_directory, error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream entry(bucket_directory / entry_name);
        ASSERT_TRUE(entry.good()) << entry_name;
    }

    // Start with a stale result so a refusal must also clear the caller's previous success.
    void expect_unchanged_after_refusal(const FixtureSpec& spec, std::string_view reason) const
    {
        const rots_tests::FixtureFiles before = rots_tests::files_under(lib);
        std::vector<WrittenFixtureCharacter> written(1);
        std::string error_message;
        EXPECT_FALSE(write_fixtures_to_lib(spec, lib, fixture_now, written, error_message));
        EXPECT_NE(error_message.find(reason), std::string::npos) << error_message;
        EXPECT_TRUE(written.empty());
        const rots_tests::FixtureFiles after = rots_tests::files_under(lib);
        EXPECT_EQ(rots_tests::changed_paths(before, after), std::set<std::string> { }) << "The refused fixture changed the lib";
    }

    // Owns the isolated caller directory, restoring the original before removing the tree.
    rots_tests::TemporaryWorkingDirectory caller_directory;
    // The caller directory the writer must return to on every path.
    std::filesystem::path saved_working_directory;
    // The temporary lib the test writes into.
    std::filesystem::path lib;
};

TEST_F(RotstoolFixtureLibWriter, WritesAVerifiedAccountAndThreeFilesPerCharacter)
{
    FixtureSpec::Character mage = make_character("testmage", 10);
    mage.skill_practices.emplace_back(SPELL_MAGIC_MISSILE, 5);
    const FixtureSpec spec = make_spec(writer_email, { mage, make_character("Testwarrior", 12) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(spec, lib, fixture_now, written, error_message)) << error_message;

    const std::filesystem::path account_path = account_directory("U-Z", writer_email);
    EXPECT_EQ(entry_names_in(lib), std::set<std::string> { "accounts" });
    EXPECT_EQ(entry_names_in(lib / "accounts"), std::set<std::string> { "U-Z" });
    EXPECT_EQ(entry_names_in(account_path.parent_path()), std::set<std::string> { writer_email });
    const std::set<std::string> expected_files { "account.json", "testmage.character.json",
        "testmage.objects.json", "testmage.exploits.json", "testwarrior.character.json",
        "testwarrior.objects.json", "testwarrior.exploits.json" };
    EXPECT_EQ(entry_names_in(account_path), expected_files);
    for (const std::string stem : { "testmage", "testwarrior" }) {
        EXPECT_EQ(rots_tests::contents_of(account_path / (stem + ".objects.json")), EMPTY_INVENTORY) << stem;
        EXPECT_EQ(rots_tests::contents_of(account_path / (stem + ".exploits.json")), EMPTY_HISTORY) << stem;
    }

    account::AccountData account;
    std::string read_error;
    ASSERT_TRUE(account::read_account_file_by_email(lib.string(), writer_email, &account, &read_error)) << read_error;
    EXPECT_TRUE(account.email_verified);
    EXPECT_EQ(account.created_at, fixture_now);
    EXPECT_EQ(account.updated_at, fixture_now);
    EXPECT_EQ(account.email_verified_at, fixture_now);
    EXPECT_EQ(account.email_verified_by, "rotstool");
    EXPECT_TRUE(account::verify_password(spec.password, account.password_hash));
    EXPECT_FALSE(account::verify_password("Wrong1pass", account.password_hash));
    const std::string account_text = rots_tests::contents_of(account_path / "account.json");
    EXPECT_EQ(account_text.find(spec.password), std::string::npos);
    EXPECT_TRUE(account::account_has_character(account, "testmage"));
    EXPECT_TRUE(account::account_has_character(account, "testwarrior"));

    char_file_u stored_mage {};
    ASSERT_TRUE(account::read_account_character_file(lib.string(), account.account_name, "testmage", &stored_mage,
        &read_error))
        << read_error;
    EXPECT_EQ(stored_mage.level, 10);
    EXPECT_EQ(stored_mage.last_logon, fixture_now);
    EXPECT_EQ(stored_mage.specials2.load_room, fixture_load_room);
    char_file_u stored_warrior {};
    ASSERT_TRUE(account::read_account_character_file(lib.string(), account.account_name, "testwarrior",
        &stored_warrior, &read_error))
        << read_error;
    EXPECT_EQ(stored_warrior.level, 12);
    EXPECT_EQ(stored_warrior.last_logon, fixture_now);
    EXPECT_EQ(stored_warrior.specials2.load_room, fixture_load_room);

    ASSERT_EQ(written.size(), 2u);
    EXPECT_EQ(written[0].name, "Testmage");
    EXPECT_EQ(written[0].idnum, FIRST_FIXTURE_IDNUM);
    EXPECT_EQ(written[0].character_file, account_path / "testmage.character.json");
    ASSERT_EQ(written[0].skill_knowledge.size(), 1u);
    EXPECT_EQ(written[0].skill_knowledge[0].first, SPELL_MAGIC_MISSILE);
    EXPECT_GT(written[0].skill_knowledge[0].second, 0);
    EXPECT_EQ(written[1].name, "Testwarrior");
    EXPECT_EQ(written[1].idnum, FIRST_FIXTURE_IDNUM + 1);
    EXPECT_EQ(written[1].character_file, account_path / "testwarrior.character.json");
    EXPECT_TRUE(written[1].skill_knowledge.empty());
    EXPECT_EQ(stored_mage.specials2.idnum, written[0].idnum);
    EXPECT_EQ(stored_warrior.specials2.idnum, written[1].idnum);
}

TEST_F(RotstoolFixtureLibWriter, StartsIdnumsAboveTheHighestInTheLib)
{
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testfirst", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    ASSERT_EQ(written.size(), 1u);
    EXPECT_EQ(written[0].idnum, FIRST_FIXTURE_IDNUM);

    ASSERT_TRUE(write_fixtures_to_lib(make_spec(second_email, { make_character("Testsecond", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    ASSERT_EQ(written.size(), 1u);
    EXPECT_EQ(written[0].idnum, FIRST_FIXTURE_IDNUM + 1);
}

TEST_F(RotstoolFixtureLibWriter, RefusesANameAlreadyInTheLibRegardlessOfCase)
{
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    EXPECT_FALSE(write_fixtures_to_lib(make_spec(second_email, { make_character("testmage", 5) }), lib, fixture_now,
        written, error_message));
    EXPECT_NE(error_message.find("testmage is already in the lib"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    EXPECT_FALSE(path_exists(account_directory("P-T", second_email)));
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
}

TEST_F(RotstoolFixtureLibWriter, RefusesANameUsedByALegacyPlayerFile)
{
    add_legacy_player_entry("P-T", "testlegacy.10.1.9000050.1700000000.0");
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testlegacy", 5) }), lib,
        fixture_now, written, error_message));
    EXPECT_NE(error_message.find("Testlegacy is already in the lib"), std::string::npos) << error_message;
    EXPECT_FALSE(path_exists(account_directory("U-Z", writer_email)));
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";

    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testnewer", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    ASSERT_EQ(written.size(), 1u);
    EXPECT_EQ(written[0].idnum, 9000051);
}

TEST_F(RotstoolFixtureLibWriter, RefusesANameBootIndexesFromABareLegacyEntry)
{
    // Boot indexes every legacy entry by the text before its first '.', whatever follows.
    add_legacy_player_entry("P-T", "testbare");
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testbare", 5) }), lib, fixture_now,
        written, error_message));
    EXPECT_NE(error_message.find("Testbare is already in the lib"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
}

TEST(RotstoolFixtureFiles, ReportsOnlyChangedPathsAndNeverStoredValues)
{
    const rots_tests::FixtureFiles before {
        { "old", "deleted data" }, { "account/file", "old secret" }, { "same", "unchanged" },
        { "directory", std::nullopt }
    };
    const rots_tests::FixtureFiles after {
        { "new", "added data" }, { "account/file", "new secret" }, { "same", "unchanged" },
        { "directory", "" }
    };
    EXPECT_EQ(rots_tests::changed_paths(before, after),
        (std::set<std::string> { "account/file", "directory", "new", "old" }));
}

TEST_F(RotstoolFixtureLibWriter, ReservesArchivedNamesAndUsesTheHighestRealIdForTheRosterInSpecOrder)
{
    const FixtureSpec existing = make_spec(writer_email, { make_character("Existing", 5) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(existing, lib, fixture_now, written, error_message)) << error_message;

    // These entries look newer than the archive but are ignored when allocating ids.
    add_legacy_player_entry("A-E", ".hidden.10.1.9100000.1700000000.0");
    add_legacy_player_entry("A-E", "CVSbackup.10.1.9200000.1700000000.0");
    add_legacy_player_entry("A-E", "extra.10.1.9300000.1700000000.0.bak");
    add_legacy_player_entry("A-E", "broken.10.1.9400000x.1700000000.0");
    add_legacy_player_entry("ZZZ", "archived.10.1.9000042.1700000000.0");
    ASSERT_FALSE(HasFatalFailure());
    const FixtureSpec collision = make_spec(second_email, { make_character("Archived", 5) });
    expect_unchanged_after_refusal(collision, "A character named Archived is already in the lib.");

    const FixtureSpec next = make_spec(second_email, { make_character("Zenith", 5), make_character("Aster", 8) });
    ASSERT_TRUE(write_fixtures_to_lib(next, lib, fixture_now, written, error_message)) << error_message;
    ASSERT_EQ(written.size(), 2u);
    EXPECT_EQ(written[0].name, "Zenith");
    EXPECT_EQ(written[0].idnum, 9000043);
    EXPECT_EQ(written[1].name, "Aster");
    EXPECT_EQ(written[1].idnum, 9000044);
    account::AccountData roster;
    const std::string root = lib.string();
    ASSERT_TRUE(account::read_account_file_by_email(root, second_email, &roster, &error_message)) << error_message;
    const std::vector<std::string> expected_names { "zenith", "aster" };
    EXPECT_EQ(roster.characters, expected_names);
}

TEST_F(RotstoolFixtureLibWriter, ReservesTheFinalIdButRefusesARosterThatWouldExceedIt)
{
    add_legacy_player_entry("P-T", "testhigh.10.1.2147483645.1700000000.0");
    ASSERT_FALSE(HasFatalFailure());
    const FixtureSpec first = make_spec(writer_email, { make_character("High", 5) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(first, lib, fixture_now, written, error_message)) << error_message;
    ASSERT_EQ(written.size(), 1u);
    constexpr int MAX_ID = std::numeric_limits<int>::max();
    EXPECT_EQ(written.front().idnum, MAX_ID - 1);

    const FixtureSpec too_many = make_spec(second_email, { make_character("Final", 5), make_character("Extra", 5) });
    expect_unchanged_after_refusal(too_many, "highest idnum, 2147483646, leaves no room for the spec's characters (2)");

    // After a successful write the legacy loop increments a long even for the last character.
    // Where that would overflow, prove allocation succeeded by reaching the later account check.
    if constexpr (std::numeric_limits<long>::max() > MAX_ID) {
        const FixtureSpec last = make_spec(second_email, { make_character("Final", 5) });
        ASSERT_TRUE(write_fixtures_to_lib(last, lib, fixture_now, written, error_message)) << error_message;
        ASSERT_EQ(written.size(), 1u);
        EXPECT_EQ(written.front().idnum, MAX_ID);
    } else {
        const FixtureSpec occupied = make_spec(writer_email, { make_character("Final", 5) });
        expect_unchanged_after_refusal(occupied, "already exists");
    }
}

TEST_F(RotstoolFixtureLibWriter, RefusesIdnumsPastTheLargestBootCanHold)
{
    // The first character would take the largest int; the second would pass it.
    add_legacy_player_entry("P-T", "testhigh.10.1.2147483646.1700000000.0");
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testfirst", 5),
                                                     make_character("Testsecond", 5) }),
        lib, fixture_now, written, error_message));
    EXPECT_NE(error_message.find("leaves no room for the spec's characters (2) at or below 2147483647"), std::string::npos)
        << error_message;
    EXPECT_TRUE(written.empty());
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
}

TEST_F(RotstoolFixtureLibWriter, RefusesALegacyIdnumTooLargeToRead)
{
    add_legacy_player_entry("P-T", "testhuge.10.1.99999999999999999999.1700000000.0");
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 5) }), lib, fixture_now,
        written, error_message));
    EXPECT_NE(error_message.find("leaves no room for the spec's characters (1)"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
}

TEST_F(RotstoolFixtureLibWriter, RefusesAnAccountThatAlreadyExists)
{
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testfirst", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testother", 5) }), lib,
        fixture_now + 60, written, error_message));
    EXPECT_NE(error_message.find("already exists"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
}

TEST_F(RotstoolFixtureLibWriter, RefusesAnAccountDirectoryThatAlreadyExists)
{
    const std::filesystem::path existing_directory = account_directory("U-Z", writer_email);
    std::error_code error;
    std::filesystem::create_directories(existing_directory, error);
    ASSERT_FALSE(error) << error.message();
    const std::filesystem::path sentinel_path = existing_directory / "sentinel.txt";
    {
        std::ofstream sentinel(sentinel_path, std::ios::binary);
        ASSERT_TRUE(sentinel.good());
        sentinel << "not written by rotstool";
    }
    const rots_tests::FixtureFiles files_before = rots_tests::files_under(lib);

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 5) }), lib, fixture_now,
        written, error_message));
    EXPECT_NE(error_message.find("already exists"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    const rots_tests::FixtureFiles files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "A refused fixture changed the account tree";
    EXPECT_EQ(rots_tests::contents_of(sentinel_path), "not written by rotstool");
}

TEST_F(RotstoolFixtureLibWriter, RefusesALibThatIsNotADirectory)
{
    const FixtureSpec spec = make_spec(writer_email, { make_character("Testmage", 5) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    const std::filesystem::path missing = lib / "missing";
    EXPECT_FALSE(write_fixtures_to_lib(spec, missing, fixture_now, written, error_message));
    EXPECT_NE(error_message.find("is not a directory"), std::string::npos) << error_message;
    EXPECT_FALSE(path_exists(missing));

    const std::filesystem::path plain_file = lib / "plain-file";
    {
        std::ofstream file(plain_file);
        file << "not a lib";
        ASSERT_TRUE(file.good());
    }
    error_message.clear();
    EXPECT_FALSE(write_fixtures_to_lib(spec, plain_file, fixture_now, written, error_message));
    EXPECT_NE(error_message.find("is not a directory"), std::string::npos) << error_message;
    EXPECT_EQ(rots_tests::contents_of(plain_file), "not a lib");
    EXPECT_EQ(entry_names_in(lib), std::set<std::string>({ "plain-file" }));
}

// The writer makes every character in memory before it writes the first file. Removing files after a
// failed write is tested by FixtureStorageOfflineTests in rotstool_private_publication_tests.cpp.
TEST_F(RotstoolFixtureLibWriter, WritesNothingWhenASecondCharacterCannotBeMade)
{
    // The maker refuses level 0.
    const FixtureSpec spec = make_spec(writer_email, { make_character("Testfirst", 5), make_character("Testsecond", 0) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    EXPECT_FALSE(write_fixtures_to_lib(spec, lib, fixture_now, written, error_message));
    EXPECT_NE(error_message.find("Testsecond"), std::string::npos) << error_message;
    EXPECT_TRUE(written.empty());
    EXPECT_EQ(entry_names_in(lib), std::set<std::string> { });
}

TEST_F(RotstoolFixtureLibWriter, RefusesAnUnreadableAccountWithoutReplacingItOrAllocatingIds)
{
    const std::filesystem::path directory = account_directory("U-Z", writer_email);
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directories(directory, error)) << error.message();
    const std::filesystem::path path = directory / "account.json";
    std::ofstream damaged(path);
    damaged << "{";
    damaged.close();
    ASSERT_TRUE(damaged.good());

    const FixtureSpec spec = make_spec(second_email, { make_character("Newcomer", 5) });
    const std::string reason = "The account record '" + path.string() + "' cannot be read:";
    expect_unchanged_after_refusal(spec, reason);
}

TEST_F(RotstoolFixtureLibWriter, ReservesTheNameOfALinkedCharacterWithoutAFile)
{
    const FixtureSpec initial = make_spec(writer_email, { make_character("First", 5), make_character("Missing", 8) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(initial, lib, fixture_now, written, error_message)) << error_message;
    ASSERT_EQ(written.size(), 2u);
    const std::filesystem::path directory = account_directory("U-Z", writer_email);
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove(directory / "missing.character.json", error)) << error.message();

    const FixtureSpec taken = make_spec(second_email, { make_character("Missing", 5) });
    expect_unchanged_after_refusal(taken, "A character named Missing is already in the lib.");

    const FixtureSpec spec = make_spec(second_email, { make_character("Newcomer", 5) });
    ASSERT_TRUE(write_fixtures_to_lib(spec, lib, fixture_now, written, error_message)) << error_message;
    ASSERT_EQ(written.size(), 1u);
    EXPECT_EQ(written.front().idnum, FIRST_FIXTURE_IDNUM + 1);
}

TEST_F(RotstoolFixtureLibWriter, WritesNothingBesideAnotherAccountWhenASecondNameIsInvalid)
{
    const FixtureSpec existing = make_spec(writer_email, { make_character("Neighbour", 5) });
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(existing, lib, fixture_now, written, error_message)) << error_message;

    // The CLI parser refuses such a name first, so this reaches the writer's own check. The new
    // account would share its letter folder with the existing one.
    const FixtureSpec spec = make_spec("writer2@example.com", { make_character("Valid", 5), make_character("Bad!", 5) });
    expect_unchanged_after_refusal(spec, "Could not write Bad!'s character file: Character names may only contain");
}

TEST_F(RotstoolFixtureLibWriter, WritesNoExploitRecordOrLegacyFile)
{
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 30) }), lib, fixture_now,
        written, error_message))
        << error_message;

    account::AccountData account;
    std::string read_error;
    ASSERT_TRUE(account::read_account_file_by_email(lib.string(), writer_email, &account, &read_error)) << read_error;
    std::vector<exploit_record> records;
    ASSERT_TRUE(account::read_account_exploit_file(lib.string(), account.account_name, "testmage", &records,
        &read_error))
        << read_error;
    EXPECT_TRUE(records.empty());

    // Only the account tree: no players/, plrobjs/ or exploits/ entries, nor anything else.
    EXPECT_EQ(entry_names_in(lib), std::set<std::string>({ "accounts" }));
}

TEST_F(RotstoolFixtureLibWriter, LeavesTheWorkingDirectoryUnchanged)
{
    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 5) }), lib, fixture_now,
        written, error_message))
        << error_message;
    std::error_code error;
    EXPECT_EQ(std::filesystem::current_path(error), saved_working_directory);

    // A failure while the maker runs in the lib restores it as well.
    EXPECT_FALSE(write_fixtures_to_lib(make_spec(second_email, { make_character("Testfailed", 0) }), lib,
        fixture_now, written, error_message));
    EXPECT_EQ(std::filesystem::current_path(error), saved_working_directory);
}

TEST_F(RotstoolFixtureLibWriter, WritesIntoALibGivenAsARelativePath)
{
    std::error_code error;
    std::filesystem::current_path(lib.parent_path(), error);
    ASSERT_FALSE(error) << error.message();

    std::vector<WrittenFixtureCharacter> written;
    std::string error_message;
    ASSERT_TRUE(write_fixtures_to_lib(make_spec(writer_email, { make_character("Testmage", 5) }), lib.filename(),
        fixture_now, written, error_message))
        << error_message;

    EXPECT_TRUE(path_exists(account_directory("U-Z", writer_email) / "testmage.character.json"));
    EXPECT_EQ(std::filesystem::current_path(error), lib.parent_path());
}
