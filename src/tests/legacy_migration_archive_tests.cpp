#include "../account_errors.h"
#include "../account_index.h"
#include "../account_management.h"
#include "../account_management_legacy_conversion.h"
#include "../db.h"
#include "../exploits_json.h"
#include "../interpre.h"
#include "rots/legacy_archive/legacy_character_archive.h"
#include "../objects_json.h"
#include "../owned_character.h"
#include "../tools/rotstool/rotstool_command.h"
#include "../utils.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

extern struct player_index_element* player_table;
extern int top_of_p_table;
extern char* motd;
void save_player(struct char_data* ch, int load_room, int index_pos);
void build_player_index(void);
void do_account(struct char_data* ch, char* argument, struct waiting_type* wtl, int cmd, int subcmd);

namespace {

constexpr const char* ACCOUNT_NAME = "alpha-admin";
constexpr const char* ACCOUNT_EMAIL = "canary.owner@example.com";
constexpr const char* ACCOUNT_PASSWORD = "ValidPass1";
constexpr const char* LEGACY_PASSWORD = "CanaryPw1";
constexpr const char* LEGACY_HOST = "canary-host.invalid";
constexpr long CREATED_AT = 1700010000;
constexpr long MIGRATED_AT = 1700020000;
constexpr long DEFAULT_IDNUM = 4242;

// Creates path (and parents); records a fatal test failure if directory creation fails.
void create_directory_checked(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::create_directories(path, error);
    ASSERT_FALSE(error) << "Failed to create directory " << path << ": " << error.message();
}

// Creates parent directories as needed and writes bytes to path; records a fatal
// test failure on directory, open, or write failure.
void write_bytes_file(const std::filesystem::path& path, std::string_view bytes)
{
    const std::filesystem::path parent_directory = path.parent_path();
    if (!parent_directory.empty()) {
        create_directory_checked(parent_directory);
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << "Failed to open fixture file for writing: " << path;
    const char* data = bytes.data();
    const auto size = static_cast<std::streamsize>(bytes.size());
    output.write(data, size);
    ASSERT_TRUE(output.good()) << "Failed to write fixture file: " << path;
}

// Reads raw bytes from path; records a test failure and returns empty string if open fails.
std::string read_bytes_file(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input.is_open()) << "Failed to open file for reading: " << path;
    if (!input.is_open()) {
        return "";
    }

    return std::string(
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>());
}

// Returns whether path exists; records a test failure and returns false if inspection fails.
bool path_exists_no_throw(const std::filesystem::path& path)
{
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    EXPECT_FALSE(error) << "Failed to inspect path " << path << ": " << error.message();
    return !error && exists;
}

// Sets path's last write time to a deterministic historical value and returns it.
std::filesystem::file_time_type set_distinct_mtime(
    const std::filesystem::path& path, int seconds_offset)
{
    std::error_code error;
    const std::filesystem::file_time_type current = std::filesystem::last_write_time(path, error);
    EXPECT_FALSE(error) << "Failed to read mtime of " << path << ": " << error.message();
    const std::filesystem::file_time_type target = current - std::chrono::seconds(seconds_offset);
    std::filesystem::last_write_time(path, target, error);
    EXPECT_FALSE(error) << "Failed to set mtime of " << path << ": " << error.message();
    const std::filesystem::file_time_type applied = std::filesystem::last_write_time(path, error);
    EXPECT_FALSE(error) << "Failed to reread mtime of " << path << ": " << error.message();
    return applied;
}

// Asserts that file exists, matches expected bytes exactly, and matches expected mtime.
void expect_archived_file_matches(const std::filesystem::path& path,
    std::string_view expected_bytes, std::filesystem::file_time_type expected_mtime)
{
    ASSERT_TRUE(path_exists_no_throw(path)) << "Missing expected file: " << path;
    const std::string actual_bytes = read_bytes_file(path);
    EXPECT_EQ(actual_bytes, expected_bytes) << "Byte mismatch for file: " << path;
    std::error_code error;
    const std::filesystem::file_time_type actual_mtime = std::filesystem::last_write_time(path, error);
    ASSERT_FALSE(error) << "Failed to read mtime of " << path << ": " << error.message();
    EXPECT_EQ(actual_mtime, expected_mtime) << "Timestamp mismatch for file: " << path;
}

// Builds a populated legacy character fixture with the given name and idnum.
char_file_u make_legacy_character(const char* name, long idnum = DEFAULT_IDNUM)
{
    char_file_u stored { };
    std::snprintf(stored.name, sizeof(stored.name), "%s", name);
    std::snprintf(stored.title, sizeof(stored.title), "%s", "the Legacy Tester");
    std::snprintf(stored.description, sizeof(stored.description), "%s", "A legacy character fixture.");
    stored.sex = 1;
    stored.race = RACE_HUMAN;
    stored.bodytype = 1;
    // Level 20 avoids build_player_index()'s randomized auto-delete for old saves (src/db.cpp:1162).
    stored.level = 20;
    stored.language = 1;
    stored.birth = 1700000000;
    stored.played = 3600;
    stored.weight = 180;
    stored.height = 70;
    stored.hometown = 1;
    stored.last_logon = 1700000500;
    stored.points.gold = 500;
    stored.points.exp = 1000;
    stored.specials2.idnum = idnum;
    stored.specials2.load_room = 1101;
    stored.specials2.alignment = 100;
    stored.profs.prof_level[PROF_WARRIOR] = 20;
    return stored;
}

// Serializes a minimal valid legacy object save payload; records a test failure on error.
std::string make_valid_object_bytes(int item_vnum = 1234)
{
    objects_json::ObjectSaveData object_data;
    object_data.rent.rentcode = RENT_CRASH;
    object_data.objects.push_back(objects_json::ObjectRecord { });
    object_data.objects[0].item_number = item_vnum;
    object_data.objects[0].wear_pos = WEAR_HEAD;

    std::string error_message;
    std::string bytes;
    EXPECT_TRUE(objects_json::object_save_data_to_binary(object_data, &bytes, &error_message))
        << error_message;
    return bytes;
}

// Serializes a minimal valid legacy exploit payload; records a test failure on error.
std::string make_valid_exploit_bytes(int int_param = 12)
{
    exploit_record record { };
    record.type = EXPLOIT_LEVEL;
    std::snprintf(record.chtime, sizeof(record.chtime), "%s", "Mon Jan  1 00:00:00 2024");
    std::snprintf(record.chVictimName, sizeof(record.chVictimName), "%s", "level");
    record.iVictimLevel = 10;
    record.iKillerLevel = 0;
    record.iIntParam = int_param;

    std::string error_message;
    std::string bytes;
    EXPECT_TRUE(exploits_json::exploit_records_to_binary({ record }, &bytes, &error_message))
        << error_message;
    return bytes;
}

// Controls which optional legacy files a fixture seeds on disk.
enum class OptionalFiles {
    All,
    PlayerOnly,
    ZeroByteExploits,
    ZeroByteObject
};

// Paths, raw bytes, and timestamps of a seeded legacy character fixture.
struct LegacyFixturePaths {
    // Path to the legacy player file under players/<bucket>/.
    std::filesystem::path player_file;
    // Path to the legacy object file under plrobjs/<bucket>/.
    std::filesystem::path object_file;
    // Path to the legacy exploits file under exploits/<bucket>/.
    std::filesystem::path exploits_file;
    // Raw bytes written to player_file.
    std::string player_bytes;
    // Raw bytes written to object_file.
    std::string object_bytes;
    // Raw bytes written to exploits_file.
    std::string exploits_bytes;
    // Historical timestamp applied to player_file.
    std::filesystem::file_time_type player_mtime { };
    // Historical timestamp applied to object_file.
    std::filesystem::file_time_type object_mtime { };
    // Historical timestamp applied to exploits_file.
    std::filesystem::file_time_type exploits_mtime { };
};

// Generates serialized legacy player text via save_player without leaving stray files behind.
std::string render_legacy_player_bytes(const char_file_u& stored)
{
    const std::string name = stored.name;
    const std::string bucket = account::account_bucket_for_name(name);
    const std::filesystem::path players_directory = std::filesystem::path("players") / bucket;
    create_directory_checked(players_directory);

    std::string bytes;
    ScopedPlayerTableReset index_scope;
    const char* name_c_str = name.c_str();
    const int index = create_entry(name_c_str);
    EXPECT_GE(index, 0) << "Expected create_entry to register legacy character " << name;
    if (index < 0) {
        return bytes;
    }

    player_table[index].level = stored.level;
    player_table[index].race = stored.race;
    player_table[index].idnum = stored.specials2.idnum;
    player_table[index].log_time = stored.last_logon;
    player_table[index].flags = stored.specials2.act;

    owned_character character;
    char_file_u mutable_store = stored;
    store_to_char(&mutable_store, character);

    descriptor_data descriptor { };
    std::snprintf(descriptor.pwd, sizeof(descriptor.pwd), "%s", LEGACY_PASSWORD);
    std::snprintf(descriptor.host, sizeof(descriptor.host), "%s", LEGACY_HOST);
    character->desc = &descriptor;

    save_player(character, stored.specials2.load_room, 0);
    const std::filesystem::path generated_path = player_table[0].ch_file;
    bytes = read_bytes_file(generated_path);
    std::error_code remove_error;
    std::filesystem::remove(generated_path, remove_error);
    EXPECT_FALSE(remove_error)
        << "Failed to remove temporary save_player output " << generated_path
        << ": " << remove_error.message();
    return bytes;
}

// Seeds legacy player (and optional object/exploit) files for stored under the working directory.
LegacyFixturePaths write_legacy_character_fixture(
    const char_file_u& stored, OptionalFiles sidecars = OptionalFiles::All)
{
    LegacyFixturePaths result;
    const std::string name = stored.name;
    result.player_bytes = render_legacy_player_bytes(stored);
    result.player_file = account::legacy_player_file_path(".", name);
    write_bytes_file(result.player_file, result.player_bytes);
    result.player_mtime = set_distinct_mtime(result.player_file, 3600);

    if (sidecars == OptionalFiles::PlayerOnly) {
        return result;
    }

    result.object_file = account::legacy_object_file_path(".", name);
    result.exploits_file = account::legacy_exploits_file_path(".", name);
    if (sidecars == OptionalFiles::ZeroByteExploits) {
        result.object_bytes = make_valid_object_bytes();
        result.exploits_bytes.clear();
    } else if (sidecars == OptionalFiles::ZeroByteObject) {
        result.object_bytes.clear();
        result.exploits_bytes = make_valid_exploit_bytes();
    } else {
        result.object_bytes = make_valid_object_bytes();
        result.exploits_bytes = make_valid_exploit_bytes();
    }

    write_bytes_file(result.object_file, result.object_bytes);
    result.object_mtime = set_distinct_mtime(result.object_file, 7200);
    write_bytes_file(result.exploits_file, result.exploits_bytes);
    result.exploits_mtime = set_distinct_mtime(result.exploits_file, 10800);
    return result;
}

// Creates standard runtime directories required by build_player_index().
void create_player_buckets()
{
    for (const char* bucket : { "A-E", "F-J", "K-O", "P-T", "U-Z", "ZZZ" }) {
        const std::filesystem::path players_directory = std::filesystem::path("players") / bucket;
        create_directory_checked(players_directory);
    }
}

// Creates and verifies the file-scope test account (ACCOUNT_NAME / ACCOUNT_EMAIL).
void create_verified_account()
{
    std::string error_message;
    ASSERT_TRUE(account::create_account(
        ".", ACCOUNT_NAME, ACCOUNT_EMAIL, ACCOUNT_PASSWORD, CREATED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::admin_verify_email(
        ".", ACCOUNT_NAME, "VerifierAdmin", CREATED_AT, nullptr, &error_message))
        << error_message;
}

// Populates a minimal descriptor ready for account menu commands.
descriptor_data make_account_menu_descriptor()
{
    descriptor_data descriptor { };
    descriptor.connected = CON_ACCTMENU;
    descriptor.output = descriptor.small_outbuf;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    std::snprintf(descriptor.account_name, sizeof(descriptor.account_name), "%s", ACCOUNT_NAME);
    std::snprintf(descriptor.account_email, sizeof(descriptor.account_email), "%s", ACCOUNT_EMAIL);
    std::snprintf(descriptor.host, sizeof(descriptor.host), "%s", LEGACY_HOST);
    return descriptor;
}

// Registers one character's legacy file in player_table so load_char() can locate it.
void index_legacy_character(const char_file_u& stored, const std::filesystem::path& player_path)
{
    const int index = create_entry(stored.name);
    ASSERT_GE(index, 0) << "Expected create_entry to add " << stored.name;
    const std::string player_path_string = player_path.string();
    std::snprintf(player_table[index].ch_file, sizeof(player_table[index].ch_file), "%s",
        player_path_string.c_str());
    player_table[index].level = stored.level;
    player_table[index].race = stored.race;
    player_table[index].idnum = stored.specials2.idnum;
    player_table[index].log_time = stored.last_logon;
    player_table[index].flags = stored.specials2.act;
}

// Temporarily overrides the global motd pointer for the duration of one test scope.
class ScopedMotdOverride {
public:
    explicit ScopedMotdOverride(char* temporary_motd)
        : m_previous_motd(motd)
    {
        motd = temporary_motd;
    }

    ~ScopedMotdOverride()
    {
        motd = m_previous_motd;
    }

private:
    // Saved global motd pointer restored on destruction.
    char* m_previous_motd;
};

// Selects whether expect_no_private_canaries checks ACCOUNT_EMAIL.
enum class EmailCheck {
    Include,
    Skip
};

// Asserts that no canary secret (including account password hash/salt when loaded) appears in output.
void expect_no_private_canaries(std::string_view log_output,
    const account::AccountData* account_data = nullptr,
    EmailCheck email_check = EmailCheck::Include)
{
    EXPECT_EQ(log_output.find(LEGACY_PASSWORD), std::string_view::npos) << "Password leaked: " << log_output;
    EXPECT_EQ(log_output.find(ACCOUNT_PASSWORD), std::string_view::npos) << "Account password leaked: " << log_output;
    if (email_check == EmailCheck::Include) {
        EXPECT_EQ(log_output.find(ACCOUNT_EMAIL), std::string_view::npos) << "Email leaked: " << log_output;
    }
    EXPECT_EQ(log_output.find(LEGACY_HOST), std::string_view::npos) << "Host leaked: " << log_output;
    if (account_data != nullptr && !account_data->password_hash.empty()) {
        EXPECT_EQ(log_output.find(account_data->password_hash), std::string_view::npos)
            << "Account password_hash leaked: " << log_output;
    }

    if (account_data != nullptr && !account_data->password_salt.empty()) {
        EXPECT_EQ(log_output.find(account_data->password_salt), std::string_view::npos)
            << "Account password_salt leaked: " << log_output;
    }
}

// Extracts the first line containing needle, or returns an empty string if absent.
std::string extract_line_containing(std::string_view text, std::string_view needle)
{
    const std::size_t hit = text.find(needle);
    if (hit == std::string_view::npos) {
        return "";
    }

    const std::size_t line_start = text.rfind('\n', hit);
    std::size_t start = 0;
    if (line_start != std::string_view::npos) {
        start = line_start + 1;
    }

    const std::size_t line_end = text.find('\n', hit);
    std::size_t length = text.size() - start;
    if (line_end != std::string_view::npos) {
        length = line_end - start;
    }

    const std::string_view line = text.substr(start, length);
    return std::string(line);
}

// Fixture isolating filesystem state and player_table for legacy migration archive tests.
class LegacyMigrationArchiveTest : public testing::Test {
private:
    // Isolates relative lib paths into a fresh portable temporary directory.
    rots_tests::TemporaryWorkingDirectory working_directory;
    // Ensures each test starts and ends with an empty player index.
    ScopedPlayerTableReset player_table_reset;
};

} // namespace

TEST_F(LegacyMigrationArchiveTest, ConversionArchivesOriginalsInsteadOfDeleting)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("aragorn", 4242);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    account::AccountData linked_account;
    account::CharacterMigrationData migration;
    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "aragorn", MIGRATED_AT, &linked_account, &migration, &error_message))
        << error_message;

    account::AccountData reloaded_account;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded_account, &error_message))
        << error_message;
    EXPECT_TRUE(account::account_has_character(reloaded_account, "aragorn"))
        << "Expected aragorn to be linked to " << ACCOUNT_NAME << " on disk.";
    ASSERT_EQ(reloaded_account.character_links.size(), 1u);
    EXPECT_EQ(reloaded_account.character_links[0].character_name, "aragorn");

    std::string owner_account;
    ASSERT_TRUE(account::find_linked_character_owner_account(".", "aragorn", &owner_account, &error_message))
        << error_message;
    EXPECT_EQ(owner_account, ACCOUNT_NAME);
    EXPECT_FALSE(path_exists_no_throw(account::account_character_snapshot_path(".", ACCOUNT_NAME, "aragorn")));

    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file));

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "aragorn");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    EXPECT_EQ(bundles[0].bundle_id, "1700020000-4242");

    const std::filesystem::path bundle_directory = bundles[0].bundle_dir;
    expect_archived_file_matches(bundle_directory / "players" / "aragorn",
        fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(bundle_directory / "plrobjs" / "aragorn.obj",
        fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(bundle_directory / "exploits" / "aragorn.exploits",
        fixture.exploits_bytes, fixture.exploits_mtime);
}

TEST_F(LegacyMigrationArchiveTest, AdminLinkFailureLeavesLegacyFilesIntactWhenAccountWriteFails)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("boromir", 4343);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    // Place a directory at account.json.tmp so write_account_file fails portably even under root.
    const std::string account_path = account::account_file_path(".", ACCOUNT_EMAIL);
    const std::filesystem::path account_tmp_conflict = account_path + ".tmp";
    create_directory_checked(account_tmp_conflict);

    std::string error_message;
    testing::internal::CaptureStderr();
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "boromir", MIGRATED_AT, nullptr, nullptr, &error_message));
    const std::string stderr_output = testing::internal::GetCapturedStderr();
    expect_no_private_canaries(error_message);
    expect_no_private_canaries(stderr_output);
    EXPECT_NE(error_message.find("ca***@ex***.com"), std::string::npos) << error_message;
    EXPECT_NE(stderr_output.find("ca***@ex***.com"), std::string::npos) << stderr_output;

    account::AccountData reloaded_account;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded_account, &error_message))
        << error_message;
    EXPECT_FALSE(account::account_has_character(reloaded_account, "boromir"));
    EXPECT_TRUE(reloaded_account.character_links.empty());

    std::string owner_account;
    ASSERT_TRUE(account::find_linked_character_owner_account(".", "boromir", &owner_account, &error_message))
        << error_message;
    EXPECT_TRUE(owner_account.empty());

    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);
    EXPECT_FALSE(account::account_character_file_exists(".", ACCOUNT_NAME, "boromir", &error_message));
    EXPECT_FALSE(account::account_object_file_exists(".", ACCOUNT_NAME, "boromir", &error_message));
    EXPECT_FALSE(account::account_exploit_file_exists(".", ACCOUNT_NAME, "boromir", &error_message));

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "boromir");
    ASSERT_TRUE(listed) << listed.error()->message;
    EXPECT_TRUE(listed.value()->empty());

    // Email containing '%' in its local part must obfuscate the whole local part (not leak prefix).
    constexpr const char* PERCENT_EMAIL = "canary%owner@example.com";
    ASSERT_TRUE(account::create_account(
        ".", "pct-admin", PERCENT_EMAIL, ACCOUNT_PASSWORD, CREATED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::admin_verify_email(
        ".", "pct-admin", "VerifierAdmin", CREATED_AT, nullptr, &error_message))
        << error_message;
    const std::string pct_account_path = account::account_file_path(".", PERCENT_EMAIL);
    create_directory_checked(pct_account_path + ".tmp");
    testing::internal::CaptureStderr();
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", "pct-admin", "boromir", MIGRATED_AT, nullptr, nullptr, &error_message));
    const std::string pct_stderr = testing::internal::GetCapturedStderr();
    EXPECT_EQ(error_message.find("canary%"), std::string::npos) << error_message;
    EXPECT_EQ(pct_stderr.find("canary%"), std::string::npos) << pct_stderr;
    EXPECT_NE(error_message.find("ca***@ex***.com"), std::string::npos) << error_message;
    EXPECT_NE(pct_stderr.find("ca***@ex***.com"), std::string::npos) << pct_stderr;
}

TEST_F(LegacyMigrationArchiveTest, SecondLinkAfterConversionIsRefusedWithoutNewBundle)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("faramir", 4444);
    write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "faramir", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "faramir", MIGRATED_AT + 1, nullptr, nullptr, &error_message));

    account::AccountData reloaded_account;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded_account, &error_message))
        << error_message;
    EXPECT_EQ(reloaded_account.updated_at, MIGRATED_AT);

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "faramir");
    ASSERT_TRUE(listed) << listed.error()->message;
    EXPECT_EQ(listed.value()->size(), 1u);
}

TEST_F(LegacyMigrationArchiveTest, ArchivesVersionedPlayerAndStaleFlatCopyWithOriginalNames)
{
    create_verified_account();
    char_file_u stale_flat = make_legacy_character("gimli", 5555);
    stale_flat.points.gold = 100;
    const std::string stale_bytes = render_legacy_player_bytes(stale_flat);
    const std::filesystem::path stale_path = account::legacy_player_file_path(".", "gimli");
    write_bytes_file(stale_path, stale_bytes);
    const std::filesystem::file_time_type stale_mtime = set_distinct_mtime(stale_path, 9000);

    char_file_u versioned = make_legacy_character("gimli", 5555);
    versioned.points.gold = 9999;
    const std::string versioned_bytes = render_legacy_player_bytes(versioned);
    const std::filesystem::path versioned_path = stale_path.string() + ".20.1.5555.1700000500.0";
    write_bytes_file(versioned_path, versioned_bytes);
    const std::filesystem::file_time_type versioned_mtime = set_distinct_mtime(versioned_path, 3600);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "gimli", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    EXPECT_FALSE(path_exists_no_throw(stale_path));
    EXPECT_FALSE(path_exists_no_throw(versioned_path));

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "gimli");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    const std::filesystem::path versioned_filename = versioned_path.filename();
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / versioned_filename, versioned_bytes, versioned_mtime);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / "gimli", stale_bytes, stale_mtime);
}

TEST_F(LegacyMigrationArchiveTest, ArchivesZeroByteExploitsAndRefusesZeroByteObject)
{
    create_verified_account();
    const char_file_u solo_char = make_legacy_character("legolas", 6001);
    write_legacy_character_fixture(solo_char, OptionalFiles::PlayerOnly);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "legolas", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> solo_listed
        = legacy_archive::list_bundles(".", "legolas");
    ASSERT_TRUE(solo_listed) << solo_listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& solo_bundles = *solo_listed.value();
    ASSERT_EQ(solo_bundles.size(), 1u);
    EXPECT_EQ(solo_bundles[0].relative_files.size(), 1u);
    EXPECT_EQ(solo_bundles[0].relative_files[0], "players/legolas");

    const char_file_u empty_exploits_char = make_legacy_character("merry", 6002);
    const LegacyFixturePaths empty_exploits_fixture = write_legacy_character_fixture(
        empty_exploits_char, OptionalFiles::ZeroByteExploits);
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "merry", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> empty_listed
        = legacy_archive::list_bundles(".", "merry");
    ASSERT_TRUE(empty_listed) << empty_listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& empty_bundles = *empty_listed.value();
    ASSERT_EQ(empty_bundles.size(), 1u);
    ASSERT_EQ(empty_bundles[0].relative_files.size(), 3u);
    expect_archived_file_matches(
        empty_bundles[0].bundle_dir / "exploits" / "merry.exploits",
        "", empty_exploits_fixture.exploits_mtime);

    const char_file_u empty_obj_char = make_legacy_character("bard", 6003);
    const LegacyFixturePaths empty_obj_fixture = write_legacy_character_fixture(
        empty_obj_char, OptionalFiles::ZeroByteObject);
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "bard", MIGRATED_AT, nullptr, nullptr, &error_message));
    EXPECT_NE(error_message.find("Truncated objects data"), std::string::npos) << error_message;
    expect_archived_file_matches(
        empty_obj_fixture.player_file, empty_obj_fixture.player_bytes, empty_obj_fixture.player_mtime);
    expect_archived_file_matches(
        empty_obj_fixture.object_file, empty_obj_fixture.object_bytes, empty_obj_fixture.object_mtime);
}

TEST_F(LegacyMigrationArchiveTest, EncodesAndDecodesWindowsReservedAndPrefixedSegmentsReversibly)
{
    const std::vector<std::string> names = {
        "con", "prn", "aux", "nul", "CON", "Prn.obj", "U-con",
        "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
        "con.1.1.42.170000.0", "con.obj", "u-foo", "u-con", "u-u-con",
        "console", "com0", "com10", "lpt0", "null", "aragorn"
    };
    for (const std::string& original : names) {
        const std::string encoded = legacy_archive::encode_portable_segment(original);
        EXPECT_EQ(legacy_archive::decode_portable_segment(encoded), original)
            << "Round-trip failed for " << original << " -> " << encoded;
    }

    EXPECT_EQ(legacy_archive::encode_portable_segment("con"), "u-con");
    EXPECT_EQ(legacy_archive::encode_portable_segment("con.1.1.42.170000.0"), "u-con.1.1.42.170000.0");
    EXPECT_EQ(legacy_archive::encode_portable_segment("u-foo"), "u-u-foo");
    EXPECT_EQ(legacy_archive::encode_portable_segment("console"), "console");
    EXPECT_EQ(legacy_archive::encode_portable_segment("com10"), "com10");
    EXPECT_EQ(legacy_archive::encode_portable_segment("aragorn"), "aragorn");
}

TEST_F(LegacyMigrationArchiveTest, UsesZzzBucketForNonLetterStartsAndNumericBundleSorting)
{
    create_verified_account();
    const char_file_u digit_char = make_legacy_character("0hero", 7001);
    const LegacyFixturePaths digit_fixture = write_legacy_character_fixture(digit_char);
    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "0hero", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    const std::filesystem::path zzz_dir = legacy_archive::character_archive_directory(".", "0hero");
    EXPECT_EQ(zzz_dir, std::filesystem::path(".") / "legacy_archive" / "ZZZ" / "0hero");
    expect_archived_file_matches(
        zzz_dir / "1700020000-7001" / "players" / "0hero",
        digit_fixture.player_bytes, digit_fixture.player_mtime);

    // Reserve 11 bundles at the exact same timestamp and idnum to verify numeric sort (-2 < -10).
    for (int iteration = 0; iteration < 11; ++iteration) {
        const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
            = legacy_archive::reserve_bundle(".", "pippin", MIGRATED_AT, 7002);
        ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
        legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
        const std::filesystem::path dummy_player = std::filesystem::path("players") / "P-T" / "pippin";
        const std::string payload = "payload-" + std::to_string(iteration);
        write_bytes_file(dummy_player, payload);
        legacy_archive::LegacyFileSet sources;
        sources.player_file = dummy_player;
        const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived
            = legacy_archive::archive_files(reserved, sources);
        ASSERT_TRUE(archived) << archived.error()->message;
    }

    // Place an empty dir and a non-bundle dir; list_bundles must skip both cleanly.
    const std::filesystem::path pippin_dir = legacy_archive::character_archive_directory(".", "pippin");
    create_directory_checked(pippin_dir / "1700020000-9999");
    create_directory_checked(pippin_dir / "not-a-bundle");
    write_bytes_file(pippin_dir / "stray-file.txt", "ignored");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "pippin");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 11u);
    EXPECT_EQ(bundles[0].bundle_id, "1700020000-7002");
    for (std::size_t index = 1; index < bundles.size(); ++index) {
        const std::string expected_id = "1700020000-7002-" + std::to_string(index + 1);
        EXPECT_EQ(bundles[index].bundle_id, expected_id);
    }

    // Verify rotstool legacy list preserves the same numeric ordering on stdout.
    std::ostringstream out;
    std::ostringstream err;
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib", ".", "pippin" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    const std::string list_output = out.str();
    const std::size_t pos_2 = list_output.find("1700020000-7002-2\t");
    const std::size_t pos_10 = list_output.find("1700020000-7002-10\t");
    ASSERT_NE(pos_2, std::string::npos);
    ASSERT_NE(pos_10, std::string::npos);
    EXPECT_LT(pos_2, pos_10);
}

TEST_F(LegacyMigrationArchiveTest, BootIndexIgnoresArchiveAndIndexesCharacterOnce)
{
    create_player_buckets();
    create_verified_account();
    const char_file_u stored = make_legacy_character("samwise", 7100);
    write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "samwise", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    build_player_index();
    int match_count = 0;
    std::string matched_file;
    for (int index = 0; index <= top_of_p_table; ++index) {
        if (player_table[index].name != nullptr && std::string(player_table[index].name) == "samwise") {
            ++match_count;
            matched_file = player_table[index].ch_file;
        }
    }

    EXPECT_EQ(match_count, 1);
    EXPECT_NE(matched_file.find("samwise.character.json"), std::string::npos) << matched_file;
    EXPECT_EQ(matched_file.find("legacy_archive"), std::string::npos) << matched_file;
}

TEST_F(LegacyMigrationArchiveTest, ArchivedCharacterRemainsUnfindableAfterRenameAndDelete)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("frodo", 7200);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "frodo", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    ASSERT_TRUE(account::admin_rename_linked_character(
        ".", ACCOUNT_NAME, "frodo", "strider", MIGRATED_AT + 10, nullptr, &error_message))
        << error_message;
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "frodo", MIGRATED_AT + 11, nullptr, nullptr, &error_message));
    EXPECT_FALSE(account::migrate_legacy_character_by_name(
        ".", ACCOUNT_NAME, "frodo", MIGRATED_AT + 12, nullptr, &error_message));
    EXPECT_FALSE(account::ensure_character_migration(
        ".", ACCOUNT_NAME, "frodo", MIGRATED_AT + 13, nullptr, &error_message));

    ASSERT_TRUE(account::admin_delete_linked_character(
        ".", ACCOUNT_NAME, "strider", MIGRATED_AT + 20, nullptr, &error_message))
        << error_message;
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "frodo", MIGRATED_AT + 21, nullptr, nullptr, &error_message));

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "frodo");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / "frodo", fixture.player_bytes, fixture.player_mtime);
}

TEST_F(LegacyMigrationArchiveTest, PartialArchiveFailureRollsBackMovedFilesAndMissingSourceCleansBundle)
{
    const char_file_u stored = make_legacy_character("eomer", 7300);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(".", "eomer", MIGRATED_AT, 7300);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();

    // Place a conflicting file at the archive exploits destination so the 3rd move fails.
    const std::filesystem::path blocker = reserved.bundle_dir / "exploits" / "eomer.exploits";
    write_bytes_file(blocker, "blocker");

    legacy_archive::LegacyFileSet sources;
    sources.player_file = fixture.player_file;
    sources.object_file = fixture.object_file;
    sources.exploits_file = fixture.exploits_file;

    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived
        = legacy_archive::archive_files(reserved, sources);
    ASSERT_FALSE(archived);
    EXPECT_NE(archived.error()->message.find("Refusing to overwrite"), std::string::npos)
        << archived.error()->message;
    EXPECT_FALSE(reserved.active);
    EXPECT_TRUE(archived.error()->unrestored_files.empty());
    EXPECT_FALSE(path_exists_no_throw(reserved.bundle_dir / "players" / "eomer"));
    EXPECT_FALSE(path_exists_no_throw(reserved.bundle_dir / "plrobjs" / "eomer.obj"));
    EXPECT_EQ(read_bytes_file(blocker), "blocker");

    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);

    // Missing required file cleans up the reserved bundle directory completely.
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> empty_reserved_outcome
        = legacy_archive::reserve_bundle(".", "eowyn", MIGRATED_AT, 7301);
    ASSERT_TRUE(empty_reserved_outcome) << empty_reserved_outcome.error()->message;
    legacy_archive::ReservedBundle empty_reserved = *empty_reserved_outcome.value();
    legacy_archive::LegacyFileSet missing_sources;
    missing_sources.player_file = std::filesystem::path("players") / "A-E" / "eowyn";
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> missing_result
        = legacy_archive::archive_files(empty_reserved, missing_sources);
    EXPECT_FALSE(missing_result);
    EXPECT_FALSE(path_exists_no_throw(empty_reserved.bundle_dir));
}

TEST_F(LegacyMigrationArchiveTest, PreExistingAddcharLinkSurvivesArchiveReservationFailure)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("theoden", 7400);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_character(".", ACCOUNT_NAME, "theoden", CREATED_AT + 5, nullptr, &error_message))
        << error_message;

    // Block archive directory creation portably by placing a regular file at legacy_archive.
    write_bytes_file("legacy_archive", "blocker");

    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "theoden", MIGRATED_AT, nullptr, nullptr, &error_message));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded, &error_message)) << error_message;
    EXPECT_TRUE(account::account_has_character(reloaded, "theoden"));
    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);
    EXPECT_FALSE(account::account_character_file_exists(".", ACCOUNT_NAME, "theoden", &error_message));
}

TEST_F(LegacyMigrationArchiveTest, ExploitWritesLoadsAndRuntimeCleanupNeverTouchArchivedOriginals)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("denethor", 7500);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "denethor", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    // Simulate a later rent staging copy and legacy exploit write, then load/write/cleanup.
    const std::filesystem::path staging_object_path = account::legacy_object_file_path(".", "denethor");
    const std::filesystem::path staging_exploits_path = account::legacy_exploits_file_path(".", "denethor");
    const std::string staging_exploit_bytes = make_valid_exploit_bytes(99);
    write_bytes_file(staging_object_path, "staging-bytes");
    write_bytes_file(staging_exploits_path, staging_exploit_bytes);

    exploit_record extra_record { };
    extra_record.type = EXPLOIT_LEVEL;
    std::snprintf(extra_record.chtime, sizeof(extra_record.chtime), "%s", "Tue Jan  2 00:00:00 2024");
    std::snprintf(extra_record.chVictimName, sizeof(extra_record.chVictimName), "%s", "level");
    extra_record.iVictimLevel = 12;
    extra_record.iIntParam = 13;
    ASSERT_TRUE(write_exploit_record_for_character(".", "denethor", extra_record, &error_message))
        << error_message;

    std::vector<exploit_record> loaded_exploits;
    ASSERT_TRUE(load_exploit_records_for_character(".", "denethor", &loaded_exploits, &error_message))
        << error_message;
    ASSERT_FALSE(loaded_exploits.empty());
    EXPECT_EQ(loaded_exploits[0].iIntParam, 13);

    ASSERT_TRUE(account::clear_account_character_runtime_support_files(".", "denethor", &error_message))
        << error_message;
    EXPECT_FALSE(path_exists_no_throw(staging_object_path));
    EXPECT_FALSE(path_exists_no_throw(staging_exploits_path));

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "denethor");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / "denethor", fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "plrobjs" / "denethor.obj", fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "exploits" / "denethor.exploits", fixture.exploits_bytes, fixture.exploits_mtime);
}

TEST_F(LegacyMigrationArchiveTest, SuccessLoggingCoversAllThreeEntryPointsWithoutPrivateData)
{
    create_verified_account();
    account::AccountData loaded_account;
    std::string error_message;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &loaded_account, &error_message))
        << error_message;

    // 1. Player account-menu link (CON_ACCTLINKNAME -> CON_ACCTLEGPWD).
    const char_file_u menu_char = make_legacy_character("haldir", 7601);
    const LegacyFixturePaths menu_fixture = write_legacy_character_fixture(menu_char);
    index_legacy_character(menu_char, menu_fixture.player_file);

    descriptor_data descriptor = make_account_menu_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);

    char link_choice[] = "3";
    nanny(&descriptor, link_choice);
    char name_input[] = "haldir";
    nanny(&descriptor, name_input);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    testing::internal::CaptureStderr();
    char password_input[] = "CanaryPw1";
    nanny(&descriptor, password_input);
    const std::string player_log = testing::internal::GetCapturedStderr();
    EXPECT_NE(player_log.find("haldir"), std::string::npos) << player_log;
    EXPECT_NE(player_log.find(ACCOUNT_NAME), std::string::npos) << player_log;
    expect_no_private_canaries(player_log, &loaded_account);
    const std::string player_output = descriptor.output;
    EXPECT_EQ(player_output.find("legacy_archive"), std::string::npos) << player_output;
    expect_no_private_canaries(player_output, &loaded_account, EmailCheck::Skip);

    // 2. Immortal `account migratechar`.
    const char_file_u imm_char = make_legacy_character("elrond", 7602);
    write_legacy_character_fixture(imm_char);
    owned_character admin;
    RELEASE(admin->player.name);
    admin->player.name = str_dup("AdminTest");
    GET_LEVEL(admin) = LEVEL_IMPL;

    testing::internal::CaptureStderr();
    char migrate_command[] = "migratechar alpha-admin elrond";
    do_account(admin, migrate_command, nullptr, 0, 0);
    const std::string imm_log = testing::internal::GetCapturedStderr();
    EXPECT_NE(imm_log.find("elrond"), std::string::npos) << imm_log;
    EXPECT_NE(imm_log.find(ACCOUNT_NAME), std::string::npos) << imm_log;
    expect_no_private_canaries(imm_log, &loaded_account);

    // 3. First selection after `account addchar` (CON_ACCTSLCT -> ensure_character_migration).
    const char_file_u addchar_char = make_legacy_character("glorfindel", 7603);
    const LegacyFixturePaths addchar_fixture = write_legacy_character_fixture(addchar_char);
    index_legacy_character(addchar_char, addchar_fixture.player_file);
    ASSERT_TRUE(account::admin_link_character(".", ACCOUNT_NAME, "glorfindel", CREATED_AT + 1, nullptr, &error_message))
        << error_message;

    char test_motd[] = "MOTD\n\r";
    ScopedMotdOverride motd_override(test_motd);
    descriptor_data select_descriptor = make_account_menu_descriptor();
    TestDescriptorRelease select_release(&select_descriptor);
    select_descriptor.connected = CON_ACCTSLCT;
    testing::internal::CaptureStderr();
    char select_name[] = "glorfindel";
    nanny(&select_descriptor, select_name);
    const std::string select_log = testing::internal::GetCapturedStderr();
    const std::string migration_line = extract_line_containing(select_log, "Migrated legacy character");
    EXPECT_EQ(select_log.find("on first selection"), select_log.rfind("on first selection"))
        << "one migration logs one line: " << select_log;
    ASSERT_FALSE(migration_line.empty()) << select_log;
    EXPECT_NE(migration_line.find("glorfindel"), std::string::npos) << migration_line;
    EXPECT_NE(migration_line.find(ACCOUNT_NAME), std::string::npos) << migration_line;
    EXPECT_NE(migration_line.find("on first selection"), std::string::npos) << migration_line;
    expect_no_private_canaries(migration_line, &loaded_account);

    // Cleanup character created on select_descriptor so no leak remains.
    if (select_descriptor.character != nullptr) {
        select_descriptor.character->desc = nullptr;
        free_char(select_descriptor.character);
        select_descriptor.character = nullptr;
    }

    // Second selection of an already-converted character must leave player_file.present false.
    account::CharacterMigrationData second_migration;
    ASSERT_TRUE(account::ensure_character_migration(
        ".", ACCOUNT_NAME, "glorfindel", MIGRATED_AT + 10, &second_migration, &error_message))
        << error_message;
    EXPECT_FALSE(second_migration.player_file.present);
}

TEST_F(LegacyMigrationArchiveTest, RotstoolLegacyListAndRestoreSupportUnlinkWriteOnceAndRefusals)
{
    create_player_buckets();
    create_verified_account();

    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "help", "legacy", "list" }, out, err), rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    EXPECT_EQ(rotstool::run_rotstool({ "help", "legacy", "restore" }, out, err), rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib", "no-such-dir", "nobody" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib", "." }, out, err),
        rotstool::EXIT_CODE_USAGE);
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib", ".", "nobody" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    EXPECT_TRUE(out.str().empty());
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "nobody" }, out, err),
        rotstool::EXIT_CODE_FAILURE);

    const char_file_u stored = make_legacy_character("celeborn", 7700);
    LegacyFixturePaths fixture = write_legacy_character_fixture(stored);
    // Use a versioned filename so build_player_index() reads level 20 instead of 0
    // and never triggers randomized stale-save auto-delete (src/db.cpp:1162).
    const std::filesystem::path versioned_player_file
        = fixture.player_file.string() + ".20.1.7700.1700000500.0";
    std::error_code rename_error;
    std::filesystem::rename(fixture.player_file, versioned_player_file, rename_error);
    ASSERT_FALSE(rename_error) << rename_error.message();
    fixture.player_file = versioned_player_file;
    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "celeborn", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    // List prints bundle ID and relative paths without private data.
    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib", ".", "celeborn" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    EXPECT_NE(out.str().find("1700020000-7700"), std::string::npos) << out.str();
    expect_no_private_canaries(out.str());

    // Restore refuses active account link without --unlink.
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "celeborn" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("--unlink"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));

    // Restore --unlink rollback removes copied legacy files if unlink fails.
    const std::filesystem::path account_folder
        = account::account_character_directory(".", ACCOUNT_NAME, "celeborn");
    const std::filesystem::path blocked_file = account_folder / "account.json.tmp";
    write_bytes_file(blocked_file / "blocker", "x");
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "celeborn" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("restored files removed"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file));
    std::error_code remove_error;
    std::filesystem::remove_all(blocked_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // Restore with --unlink copies originals back, preserves bytes/mtime, unlinks account, and keeps archive.
    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "celeborn" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded, &error_message)) << error_message;
    EXPECT_FALSE(account::account_has_character(reloaded, "celeborn"));
    EXPECT_TRUE(reloaded.character_links.empty());
    EXPECT_FALSE(account::account_character_file_exists(".", ACCOUNT_NAME, "celeborn", &error_message));
    EXPECT_FALSE(account::account_object_file_exists(".", ACCOUNT_NAME, "celeborn", &error_message));
    EXPECT_FALSE(account::account_exploit_file_exists(".", ACCOUNT_NAME, "celeborn", &error_message));

    // Boot index succeeds on the restored legacy character.
    build_player_index();

    // Archive remains intact (write-once), and restoring over existing live files is refused.
    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "celeborn");
    ASSERT_TRUE(listed) << listed.error()->message;
    ASSERT_EQ(listed.value()->size(), 1u);
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "celeborn" }, out, err),
        rotstool::EXIT_CODE_FAILURE);

    // Re-migrating creates a second bundle; restore without --bundle is refused as ambiguous.
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "celeborn", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "celeborn" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("--bundle"), std::string::npos) << err.str();

    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool(
                  { "legacy", "restore", "--lib", ".", "--bundle", "1700020000-7700-2", "--unlink", "celeborn" },
                  out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);
}

TEST_F(LegacyMigrationArchiveTest, RotstoolLegacyRestoreHandlesWindowsReservedZzzAndTamperedBundles)
{
    create_player_buckets();
    create_verified_account();

    // Windows reserved stem with versioned extension.
    char_file_u con_char = make_legacy_character("con", 8101);
    const std::string con_bytes = render_legacy_player_bytes(con_char);
    const std::filesystem::path con_path = std::filesystem::path("players") / "A-E" / "con.20.1.8101.1700000500.0";
    write_bytes_file(con_path, con_bytes);
    const std::filesystem::file_time_type con_mtime = set_distinct_mtime(con_path, 4000);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "con", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;
    const std::filesystem::path con_archived = legacy_archive::character_archive_directory(".", "con")
        / "1700020000-8101" / "players" / "u-con.20.1.8101.1700000500.0";
    expect_archived_file_matches(con_archived, con_bytes, con_mtime);

    std::ostringstream out;
    std::ostringstream err;
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "con" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(con_path, con_bytes, con_mtime);

    // Tampered bundle containing another character's filename must be refused before copying.
    const std::filesystem::path con_bundle = legacy_archive::character_archive_directory(".", "con") / "1700020000-8101";
    write_bytes_file(con_bundle / "players" / "bob", "evil");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restore_result
        = legacy_archive::restore_bundle(".", "con", "1700020000-8101");
    ASSERT_FALSE(restore_result);
    EXPECT_NE(restore_result.error()->message.find("unexpected file"), std::string::npos)
        << restore_result.error()->message;
    EXPECT_FALSE(path_exists_no_throw(std::filesystem::path("players") / "A-E" / "bob"));

    // Non-letter start lands in ZZZ bucket.
    const char_file_u zzz_char = make_legacy_character("0hero", 8102);
    const LegacyFixturePaths zzz_fixture = write_legacy_character_fixture(zzz_char);
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "0hero", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "0hero" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(zzz_fixture.player_file, zzz_fixture.player_bytes, zzz_fixture.player_mtime);
}

TEST_F(LegacyMigrationArchiveTest, ArchiveRollbackDoubleFaultLeavesUnrestoredFileInArchive)
{
    const char_file_u stored = make_legacy_character("radagast", 8301);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(".", "radagast", MIGRATED_AT, 8301);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();

    legacy_archive::LegacyFileSet sources;
    sources.player_file = fixture.player_file;
    sources.object_file = fixture.object_file;
    sources.exploits_file = fixture.exploits_file;

    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived_outcome
        = legacy_archive::archive_files(reserved, sources);
    ASSERT_TRUE(archived_outcome) << archived_outcome.error()->message;
    legacy_archive::ArchivedBundle archived = *archived_outcome.value();

    // Occupy the original player path so rollback cannot overwrite it.
    write_bytes_file(fixture.player_file, "new-occupant");

    const legacy_archive::ArchiveOutcome<legacy_archive::RollbackResult> rolled_back
        = legacy_archive::rollback_archived_bundle(archived);
    ASSERT_FALSE(rolled_back);
    EXPECT_NE(rolled_back.error()->message.find("Refusing to overwrite"), std::string::npos)
        << rolled_back.error()->message;

    // Only the unrestored player file remains tracked; sidecars rolled back cleanly.
    ASSERT_EQ(archived.moved_files.size(), 1u);
    expect_archived_file_matches(
        archived.bundle_dir / "players" / "radagast", fixture.player_bytes, fixture.player_mtime);
    EXPECT_EQ(read_bytes_file(fixture.player_file), "new-occupant");
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);
}

TEST_F(LegacyMigrationArchiveTest, RetainedLinkMovesRemainingLegacyFilesIntoANewBundle)
{
    const char_file_u stored = make_legacy_character("radagast", 8302);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    account::StagedLegacyMigration staged;
    staged.sources.player_file = fixture.player_file;
    staged.sources.object_file = fixture.object_file;
    staged.sources.exploits_file = fixture.exploits_file;
    staged.idnum = 8302;

    const std::string note = account::retire_remaining_legacy_files_for_retained_link(
        ".", ACCOUNT_NAME, "radagast", MIGRATED_AT, staged);

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "radagast");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    EXPECT_EQ(note, " Remaining live legacy files were moved to archive bundle '" + bundles[0].bundle_id + "'.");
    EXPECT_EQ(bundles[0].relative_files.size(), 3u);
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file));

    // With no player file left, boot has nothing to find, so nothing more is done.
    EXPECT_EQ(account::retire_remaining_legacy_files_for_retained_link(
                  ".", ACCOUNT_NAME, "radagast", MIGRATED_AT, staged),
        "");
}

TEST_F(LegacyMigrationArchiveTest, RetainedLinkCompletesAPartlyFilledBundle)
{
    const char_file_u stored = make_legacy_character("radagast", 8303);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    // An earlier failure left the versioned player file in its bundle and the flat copy in place.
    std::filesystem::path versioned_file = fixture.player_file;
    versioned_file += ".20.1.1700000500.8303.0";
    write_bytes_file(versioned_file, fixture.player_bytes);
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(".", "radagast", MIGRATED_AT, 8303);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    const legacy_archive::ReservedBundle& reserved = *reserved_outcome.value();
    legacy_archive::LegacyFileSet player_only;
    player_only.player_file = versioned_file;
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> partial
        = legacy_archive::archive_remaining_files_into_bundle(
            reserved.bundle_dir, reserved.bundle_id, player_only);
    ASSERT_TRUE(partial) << partial.error()->message;

    account::StagedLegacyMigration staged;
    staged.sources.player_file = versioned_file;
    staged.sources.stale_flat_player_file = fixture.player_file;
    staged.sources.object_file = fixture.object_file;
    staged.sources.exploits_file = fixture.exploits_file;
    staged.idnum = 8303;
    staged.partial_bundle_dir = reserved.bundle_dir;
    staged.partial_bundle_id = reserved.bundle_id;

    const std::string note = account::retire_remaining_legacy_files_for_retained_link(
        ".", ACCOUNT_NAME, "radagast", MIGRATED_AT, staged);
    EXPECT_EQ(note, " Remaining live legacy files were moved to archive bundle '" + reserved.bundle_id + "'.");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "radagast");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    EXPECT_EQ(bundles[0].relative_files.size(), 4u);
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
}

TEST_F(LegacyMigrationArchiveTest, RestoreRefusesLiveSidecarCollisionAndSymlinkInsideBundle)
{
    const char_file_u stored = make_legacy_character("arwen", 8401);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(".", "arwen", MIGRATED_AT, 8401);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();

    legacy_archive::LegacyFileSet sources;
    sources.player_file = fixture.player_file;
    sources.object_file = fixture.object_file;
    sources.exploits_file = fixture.exploits_file;

    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived_outcome
        = legacy_archive::archive_files(reserved, sources);
    ASSERT_TRUE(archived_outcome) << archived_outcome.error()->message;
    const legacy_archive::ArchivedBundle& archived = *archived_outcome.value();

    // Pre-create live object file only: restore must refuse without writing players/A-E/arwen.
    write_bytes_file(fixture.object_file, "existing-live-obj");
    EXPECT_FALSE(legacy_archive::restore_bundle(".", "arwen", archived.bundle_id));
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    EXPECT_EQ(read_bytes_file(fixture.object_file), "existing-live-obj");

    std::error_code remove_error;
    std::filesystem::remove(fixture.object_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // Trailing-dash bundle id must be rejected.
    EXPECT_FALSE(legacy_archive::restore_bundle(".", "arwen", "1700020000-8401-"));

    // Restoring into a fresh lib missing players/, plrobjs/, and exploits/ creates them cleanly.
    const std::filesystem::path fresh_lib = std::filesystem::path("fresh-restore-lib");
    const std::filesystem::path fresh_archive_dir = fresh_lib / "legacy_archive" / "A-E" / "arwen" / archived.bundle_id;
    create_directory_checked(fresh_archive_dir);
    std::error_code copy_error;
    std::filesystem::copy(archived.bundle_dir, fresh_archive_dir, std::filesystem::copy_options::recursive, copy_error);
    ASSERT_FALSE(copy_error) << copy_error.message();
    // std::filesystem::copy does not preserve mtimes, so restore fixture mtimes on the test bundle.
    std::error_code time_error;
    std::filesystem::last_write_time(fresh_archive_dir / "players" / "arwen", fixture.player_mtime, time_error);
    ASSERT_FALSE(time_error) << time_error.message();
    std::filesystem::last_write_time(fresh_archive_dir / "plrobjs" / "arwen.obj", fixture.object_mtime, time_error);
    ASSERT_FALSE(time_error) << time_error.message();
    std::filesystem::last_write_time(fresh_archive_dir / "exploits" / "arwen.exploits", fixture.exploits_mtime, time_error);
    ASSERT_FALSE(time_error) << time_error.message();
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> fresh_result
        = legacy_archive::restore_bundle(fresh_lib, "arwen", archived.bundle_id);
    ASSERT_TRUE(fresh_result) << fresh_result.error()->message;
    expect_archived_file_matches(fresh_lib / "players" / "A-E" / "arwen", fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fresh_lib / "plrobjs" / "A-E" / "arwen.obj", fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fresh_lib / "exploits" / "A-E" / "arwen.exploits", fixture.exploits_bytes, fixture.exploits_mtime);

    // Duplicate decoded destination (e.g. players/arwen and players/u-arwen) must be refused.
    write_bytes_file(archived.bundle_dir / "players" / "u-arwen", "dup");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> duplicate_restore
        = legacy_archive::restore_bundle(".", "arwen", archived.bundle_id);
    ASSERT_FALSE(duplicate_restore);
    EXPECT_NE(duplicate_restore.error()->message.find("duplicate destination"), std::string::npos)
        << duplicate_restore.error()->message;
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    std::filesystem::remove(archived.bundle_dir / "players" / "u-arwen", remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // Symlink placed inside a bundle must be rejected when listing or restoring.
    const std::filesystem::path target_file = std::filesystem::path("outside-secret.txt");
    write_bytes_file(target_file, "secret");
    std::error_code symlink_error;
    const std::filesystem::path symlink_path = archived.bundle_dir / "players" / "arwen-link";
    std::error_code cwd_error;
    const std::filesystem::path cwd = std::filesystem::current_path(cwd_error);
    ASSERT_FALSE(cwd_error) << cwd_error.message();
    const std::filesystem::path target_path = cwd / target_file;
    std::filesystem::create_symlink(target_path, symlink_path, symlink_error);
    if (symlink_error) {
        GTEST_SKIP() << "Filesystem does not support symlinks: " << symlink_error.message();
    }

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> symlink_listed
        = legacy_archive::list_bundles(".", "arwen");
    ASSERT_FALSE(symlink_listed);
    EXPECT_NE(symlink_listed.error()->message.find("symlink"), std::string::npos)
        << symlink_listed.error()->message;
    EXPECT_FALSE(legacy_archive::restore_bundle(".", "arwen", archived.bundle_id));
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
}

TEST_F(LegacyMigrationArchiveTest, AdminLinkRefusesOverwritingExistingAccountNativeCharacter)
{
    create_verified_account();
    const char_file_u original = make_legacy_character("elrond", 8501);
    const LegacyFixturePaths fixture = write_legacy_character_fixture(original);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "elrond", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    const std::filesystem::path account_char_path
        = account::account_character_player_path(".", ACCOUNT_NAME, "elrond");
    const std::string original_account_json = read_bytes_file(account_char_path);

    // Plant a fresh live legacy player file with modified fields; re-migrating must refuse
    // (including with mixed-case character name).
    char_file_u replacement = make_legacy_character("elrond", 8501);
    std::snprintf(replacement.title, sizeof(replacement.title), "%s", "the Overwrite Attempt");
    const std::string replacement_bytes = render_legacy_player_bytes(replacement);
    write_bytes_file(fixture.player_file, replacement_bytes);
    const std::filesystem::file_time_type replacement_mtime = set_distinct_mtime(fixture.player_file, 2400);

    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "Elrond", MIGRATED_AT + 10, nullptr, nullptr, &error_message));
    EXPECT_NE(error_message.find("already migrated"), std::string::npos) << error_message;
    EXPECT_EQ(read_bytes_file(account_char_path), original_account_json);
    expect_archived_file_matches(fixture.player_file, replacement_bytes, replacement_mtime);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded, &error_message)) << error_message;
    EXPECT_EQ(reloaded.updated_at, MIGRATED_AT);

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "elrond");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / "elrond", fixture.player_bytes, fixture.player_mtime);
}

TEST_F(LegacyMigrationArchiveTest, RotstoolLegacyRestoreUnlinkBacksUpReplacedAccountFiles)
{
    create_player_buckets();
    create_verified_account();
    account::AccountData loaded_account;
    std::string error_message;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &loaded_account, &error_message))
        << error_message;

    const char_file_u stored = make_legacy_character("faramir", 8502);
    LegacyFixturePaths fixture = write_legacy_character_fixture(stored);
    const std::filesystem::path versioned_player_file
        = fixture.player_file.string() + ".20.1.8502.1700000500.0";
    std::error_code rename_error;
    std::filesystem::rename(fixture.player_file, versioned_player_file, rename_error);
    ASSERT_FALSE(rename_error) << rename_error.message();
    fixture.player_file = versioned_player_file;

    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "faramir", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    // Modify the account-native character JSON so the backup is distinguishable from the archive.
    char_file_u updated_account_char = stored;
    updated_account_char.points.gold = 9876;
    ASSERT_TRUE(account::write_account_character_file(
        ".", ACCOUNT_NAME, updated_account_char, &error_message))
        << error_message;

    const std::filesystem::path account_char_path
        = account::account_character_player_path(".", ACCOUNT_NAME, "faramir");
    const std::filesystem::path account_obj_path
        = account::account_character_object_path(".", ACCOUNT_NAME, "faramir");
    const std::filesystem::path account_exploits_path
        = account::account_character_exploits_path(".", ACCOUNT_NAME, "faramir");
    const std::string expected_char_json = read_bytes_file(account_char_path);
    const std::string expected_obj_json = read_bytes_file(account_obj_path);
    const std::string expected_exploits_json = read_bytes_file(account_exploits_path);
    const std::filesystem::file_time_type char_mtime = set_distinct_mtime(account_char_path, 5000);
    const std::filesystem::file_time_type obj_mtime = set_distinct_mtime(account_obj_path, 5100);
    const std::filesystem::file_time_type exploits_mtime = set_distinct_mtime(account_exploits_path, 5200);

    // Help text and --unlink refusal hint must mention backing up and deleting the account copy.
    std::ostringstream out;
    std::ostringstream err;
    ASSERT_EQ(rotstool::run_rotstool({ "help", "legacy", "restore" }, out, err), rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    EXPECT_NE(out.str().find("backs up"), std::string::npos) << out.str();
    EXPECT_NE(out.str().find("deletes"), std::string::npos) << out.str();

    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("back up"), std::string::npos) << err.str();
    EXPECT_NE(err.str().find("delete"), std::string::npos) << err.str();

    // Failed restore_bundle (live legacy player file present) must leave NO replaced-account-* backup.
    const std::filesystem::path char_archive_dir = legacy_archive::character_archive_directory(".", "faramir");
    const auto count_backup_dirs = [&char_archive_dir]() -> std::vector<std::filesystem::path> {
        std::vector<std::filesystem::path> dirs;
        std::error_code iter_error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(char_archive_dir, iter_error);
        EXPECT_FALSE(iter_error) << iter_error.message();
        while (!iter_error && iterator != end_iterator) {
            const std::filesystem::path entry_path = iterator->path();
            const std::filesystem::path entry_filename = entry_path.filename();
            const std::string entry_name = entry_filename.string();
            if (entry_name.rfind("replaced-account-", 0) == 0) {
                dirs.push_back(entry_path);
            }
            iterator.increment(iter_error);
            EXPECT_FALSE(iter_error) << iter_error.message();
        }
        return dirs;
    };

    write_bytes_file(fixture.player_file, "live-blocker");
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_TRUE(count_backup_dirs().empty());
    std::error_code remove_error;
    std::filesystem::remove(fixture.player_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // Run restore --unlink and confirm replaced-account-* backup exists with exact bytes/mtimes,
    // restored legacy files hold original legacy bytes, account copy is deleted, and archive stays intact.
    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    const std::string restore_out = out.str();
    const std::string restore_err = err.str();
    EXPECT_NE(restore_out.find("backup=replaced-account-"), std::string::npos) << restore_out;
    expect_no_private_canaries(restore_out, &loaded_account);
    expect_no_private_canaries(restore_err, &loaded_account);

    const std::vector<std::filesystem::path> backup_dirs = count_backup_dirs();
    ASSERT_EQ(backup_dirs.size(), 1u);
    expect_archived_file_matches(backup_dirs[0] / "faramir.character.json", expected_char_json, char_mtime);
    expect_archived_file_matches(backup_dirs[0] / "faramir.objects.json", expected_obj_json, obj_mtime);
    expect_archived_file_matches(backup_dirs[0] / "faramir.exploits.json", expected_exploits_json, exploits_mtime);

    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded, &error_message)) << error_message;
    EXPECT_FALSE(account::account_has_character(reloaded, "faramir"));
    EXPECT_TRUE(reloaded.character_links.empty());
    EXPECT_FALSE(account::account_character_file_exists(".", ACCOUNT_NAME, "faramir", &error_message));
    EXPECT_FALSE(account::account_object_file_exists(".", ACCOUNT_NAME, "faramir", &error_message));
    EXPECT_FALSE(account::account_exploit_file_exists(".", ACCOUNT_NAME, "faramir", &error_message));

    // list_bundles must skip replaced-account-* directories and keep the original bundle intact.
    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(".", "faramir");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    EXPECT_EQ(bundles[0].idnum, 8502L);
    expect_archived_file_matches(
        bundles[0].bundle_dir / "players" / "faramir.20.1.8502.1700000500.0",
        fixture.player_bytes, fixture.player_mtime);

    // Calling backup_replaced_account_files twice at the same timestamp/idnum uses -2 suffix.
    const std::filesystem::path sample_source = std::filesystem::path("sample-account.json");
    write_bytes_file(sample_source, "sample-1");
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> first_backup
        = legacy_archive::backup_replaced_account_files(
            ".", "samplechar", MIGRATED_AT, 42, { sample_source });
    ASSERT_TRUE(first_backup) << first_backup.error()->message;
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> second_backup
        = legacy_archive::backup_replaced_account_files(
            ".", "samplechar", MIGRATED_AT, 42, { sample_source });
    ASSERT_TRUE(second_backup) << second_backup.error()->message;
    EXPECT_EQ(first_backup.value()->backup_id, "replaced-account-1700020000-42");
    EXPECT_EQ(second_backup.value()->backup_id, "replaced-account-1700020000-42-2");

    // Calling backup_replaced_account_files with missing files creates no directory.
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> empty_backup
        = legacy_archive::backup_replaced_account_files(
            ".", "nobody", MIGRATED_AT, 1, { "accounts/missing.character.json" });
    ASSERT_TRUE(empty_backup) << empty_backup.error()->message;
    EXPECT_TRUE(empty_backup.value()->backup_id.empty());
    const std::filesystem::path nobody_archive_dir = legacy_archive::character_archive_directory(".", "nobody");
    EXPECT_FALSE(path_exists_no_throw(nobody_archive_dir));

    // Symlink source passed to backup_replaced_account_files must be refused.
    std::error_code cwd_error;
    const std::filesystem::path cwd = std::filesystem::current_path(cwd_error);
    ASSERT_FALSE(cwd_error) << cwd_error.message();
    const std::filesystem::path symlink_source = std::filesystem::path("sample-link.json");
    std::error_code symlink_error;
    std::filesystem::create_symlink(cwd / sample_source, symlink_source, symlink_error);
    if (!symlink_error) {
        EXPECT_FALSE(legacy_archive::backup_replaced_account_files(
            ".", "symlinkchar", MIGRATED_AT, 43, { symlink_source }));
        const std::filesystem::path symlink_char_dir = legacy_archive::character_archive_directory(".", "symlinkchar");
        EXPECT_FALSE(path_exists_no_throw(symlink_char_dir));
    }

    // Tampered link.object_path = "account.json" must be refused before restoring or backing up.
    const char_file_u tampered_char = make_legacy_character("pippin", 8505);
    LegacyFixturePaths tampered_fixture = write_legacy_character_fixture(tampered_char);
    const std::filesystem::path versioned_pippin
        = tampered_fixture.player_file.string() + ".20.1.8505.1700000500.0";
    std::filesystem::rename(tampered_fixture.player_file, versioned_pippin, rename_error);
    ASSERT_FALSE(rename_error) << rename_error.message();
    tampered_fixture.player_file = versioned_pippin;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "pippin", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    account::AccountData tampered_account;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &tampered_account, &error_message)) << error_message;
    ASSERT_FALSE(tampered_account.character_links.empty());
    tampered_account.character_links[0].object_path = "account.json";
    ASSERT_TRUE(account::write_account_file(".", tampered_account, &error_message)) << error_message;

    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "pippin" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_FALSE(path_exists_no_throw(tampered_fixture.player_file));
    const std::filesystem::path pippin_archive_dir = legacy_archive::character_archive_directory(".", "pippin");
    std::error_code pippin_iter_error;
    const std::filesystem::directory_iterator pippin_end;
    std::filesystem::directory_iterator pippin_it(pippin_archive_dir, pippin_iter_error);
    while (!pippin_iter_error && pippin_it != pippin_end) {
        const std::filesystem::path entry_path = pippin_it->path();
        const std::filesystem::path entry_filename = entry_path.filename();
        const std::string entry_name = entry_filename.string();
        EXPECT_NE(entry_name.rfind("replaced-account-", 0), 0u) << entry_name;
        pippin_it.increment(pippin_iter_error);
    }
    ASSERT_FALSE(pippin_iter_error) << pippin_iter_error.message();

    // Valid nested link.object_path beside a stale canonical objects.json backs up only the linked file.
    const std::filesystem::path pippin_account_dir
        = account::account_character_directory(".", ACCOUNT_NAME, "pippin");
    const std::filesystem::path nested_object_path = pippin_account_dir / "sub" / "pippin.objects.json";
    const std::string original_pippin_obj_json
        = read_bytes_file(account::account_character_object_path(".", ACCOUNT_NAME, "pippin"));
    write_bytes_file(nested_object_path, original_pippin_obj_json);
    // Write raw account.json on disk because write_account_file() normalizes safe nested paths back.
    const std::filesystem::path account_json_path = pippin_account_dir / "account.json";
    std::string raw_account_json = read_bytes_file(account_json_path);
    constexpr std::string_view old_object_path = "\"object_path\": \"account.json\"";
    const std::size_t object_path_pos = raw_account_json.find(old_object_path);
    ASSERT_NE(object_path_pos, std::string::npos) << raw_account_json;
    const std::size_t old_object_path_size = old_object_path.size();
    raw_account_json.replace(
        object_path_pos, old_object_path_size,
        "\"object_path\": \"sub/pippin.objects.json\"");
    write_bytes_file(account_json_path, raw_account_json);
    // Plant a stale canonical file alongside the nested copy to confirm no duplicate-basename failure.
    write_bytes_file(account::account_character_object_path(".", ACCOUNT_NAME, "pippin"), "stale-canonical");

    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "pippin" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    std::vector<std::filesystem::path> pippin_backups;
    std::filesystem::directory_iterator pippin_after_it(pippin_archive_dir, pippin_iter_error);
    while (!pippin_iter_error && pippin_after_it != pippin_end) {
        const std::filesystem::path entry_path = pippin_after_it->path();
        const std::filesystem::path entry_filename = entry_path.filename();
        const std::string entry_name = entry_filename.string();
        if (entry_name.rfind("replaced-account-", 0) == 0) {
            pippin_backups.push_back(entry_path);
        }
        pippin_after_it.increment(pippin_iter_error);
    }
    ASSERT_FALSE(pippin_iter_error) << pippin_iter_error.message();
    ASSERT_EQ(pippin_backups.size(), 1u);
    EXPECT_EQ(read_bytes_file(pippin_backups[0] / "pippin.objects.json"), original_pippin_obj_json);
}

// Seeds a versioned legacy character, links it to ACCOUNT_NAME, and returns its original files.
LegacyFixturePaths link_versioned_legacy_character(const char* name, long idnum, OptionalFiles sidecars)
{
    const char_file_u stored = make_legacy_character(name, idnum);
    LegacyFixturePaths fixture = write_legacy_character_fixture(stored, sidecars);
    const std::string idnum_text = std::to_string(idnum);
    const std::filesystem::path versioned_player_file
        = fixture.player_file.string() + ".20.1." + idnum_text + ".1700000500.0";
    std::error_code rename_error;
    std::filesystem::rename(fixture.player_file, versioned_player_file, rename_error);
    EXPECT_FALSE(rename_error) << rename_error.message();
    fixture.player_file = versioned_player_file;

    std::string error_message;
    EXPECT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, name, MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;
    return fixture;
}

// Returns the replaced-account-* backup directories stored for character_name.
std::vector<std::filesystem::path> find_account_backups(const char* character_name)
{
    std::vector<std::filesystem::path> backups;
    const std::filesystem::path archive_dir = legacy_archive::character_archive_directory(".", character_name);
    std::error_code error;
    const std::filesystem::directory_iterator end_iterator;
    std::filesystem::directory_iterator iterator(archive_dir, error);
    while (!error && iterator != end_iterator) {
        const std::filesystem::path entry_path = iterator->path();
        const std::filesystem::path entry_filename = entry_path.filename();
        const std::string entry_name = entry_filename.string();
        if (entry_name.rfind("replaced-account-", 0) == 0) {
            backups.push_back(entry_path);
        }
        iterator.increment(error);
    }
    EXPECT_FALSE(error) << error.message();
    return backups;
}

// A character that played after its conversion has a live plrobjs/<name>.obj from its last save.
TEST_F(LegacyMigrationArchiveTest, RestoreUnlinkBacksUpAndReplacesFilesLeftBySaves)
{
    create_player_buckets();
    create_verified_account();
    const LegacyFixturePaths fixture
        = link_versioned_legacy_character("faramir", 8601, OptionalFiles::All);

    const std::string played_object_bytes = make_valid_object_bytes(4321);
    const std::string played_exploit_bytes = make_valid_exploit_bytes(19);
    write_bytes_file(fixture.object_file, played_object_bytes);
    write_bytes_file(fixture.exploits_file, played_exploit_bytes);
    const std::filesystem::file_time_type played_object_mtime = set_distinct_mtime(fixture.object_file, 600);
    const std::filesystem::file_time_type played_exploits_mtime = set_distinct_mtime(fixture.exploits_file, 700);

    // Without --unlink nothing moves.
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    expect_archived_file_matches(fixture.object_file, played_object_bytes, played_object_mtime);
    EXPECT_TRUE(find_account_backups("faramir").empty());

    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    expect_archived_file_matches(fixture.object_file, fixture.object_bytes, fixture.object_mtime);
    expect_archived_file_matches(fixture.exploits_file, fixture.exploits_bytes, fixture.exploits_mtime);

    const std::vector<std::filesystem::path> backups = find_account_backups("faramir");
    ASSERT_EQ(backups.size(), 1u);
    expect_archived_file_matches(backups[0] / "faramir.obj", played_object_bytes, played_object_mtime);
    expect_archived_file_matches(backups[0] / "faramir.exploits", played_exploit_bytes, played_exploits_mtime);
    EXPECT_TRUE(path_exists_no_throw(backups[0] / "faramir.character.json"));
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file.string() + ".replaced-pending"));
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file.string() + ".replaced-pending"));
    build_player_index();
}

// Gear saved after the conversion must not stay live beside an archived character that had none.
TEST_F(LegacyMigrationArchiveTest, RestoreUnlinkRemovesSavedObjectsTheBundleLacks)
{
    create_player_buckets();
    create_verified_account();
    const LegacyFixturePaths fixture
        = link_versioned_legacy_character("faramir", 8602, OptionalFiles::PlayerOnly);
    const std::filesystem::path live_object_file = account::legacy_object_file_path(".", "faramir");
    const std::string played_object_bytes = make_valid_object_bytes(4321);
    write_bytes_file(live_object_file, played_object_bytes);

    std::ostringstream out;
    std::ostringstream err;
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(fixture.player_file, fixture.player_bytes, fixture.player_mtime);
    EXPECT_FALSE(path_exists_no_throw(live_object_file));
    const std::vector<std::filesystem::path> backups = find_account_backups("faramir");
    ASSERT_EQ(backups.size(), 1u);
    EXPECT_EQ(read_bytes_file(backups[0] / "faramir.obj"), played_object_bytes);
}

TEST_F(LegacyMigrationArchiveTest, FailedRestoreUnlinkPutsFilesLeftBySavesBack)
{
    create_player_buckets();
    create_verified_account();
    const LegacyFixturePaths fixture
        = link_versioned_legacy_character("faramir", 8603, OptionalFiles::All);
    const std::string played_object_bytes = make_valid_object_bytes(4321);
    write_bytes_file(fixture.object_file, played_object_bytes);
    const std::filesystem::file_time_type played_mtime = set_distinct_mtime(fixture.object_file, 600);

    constexpr std::filesystem::perms played_permissions = std::filesystem::perms::owner_read
        | std::filesystem::perms::owner_write | std::filesystem::perms::group_read;
    std::error_code permissions_error;
    std::filesystem::permissions(fixture.object_file, played_permissions, permissions_error);
    ASSERT_FALSE(permissions_error) << permissions_error.message();

    // A live player file still refuses the restore, and leaves no backup behind.
    write_bytes_file(fixture.player_file, "live-blocker");
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_EQ(read_bytes_file(fixture.player_file), "live-blocker");
    expect_archived_file_matches(fixture.object_file, played_object_bytes, played_mtime);
    const std::filesystem::file_status object_status
        = std::filesystem::status(fixture.object_file, permissions_error);
    ASSERT_FALSE(permissions_error) << permissions_error.message();
    EXPECT_EQ(object_status.permissions(), played_permissions);
    EXPECT_TRUE(find_account_backups("faramir").empty());
    std::error_code remove_error;
    std::filesystem::remove(fixture.player_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // A failed unlink removes the restored files, puts the saved objects back and keeps the backup.
    // A folder in the way of account.json.tmp fails it before account.json is replaced.
    const std::filesystem::path account_folder
        = account::account_character_directory(".", ACCOUNT_NAME, "faramir");
    const std::filesystem::path blocked_file = account_folder / "account.json.tmp";
    write_bytes_file(blocked_file / "blocker", "x");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("account backup retained as"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file));
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file));
    expect_archived_file_matches(fixture.object_file, played_object_bytes, played_mtime);
    EXPECT_EQ(find_account_backups("faramir").size(), 1u);
    std::filesystem::remove_all(blocked_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // A set-aside file from an interrupted run refuses the restore and is left alone.
    const std::filesystem::path interrupted_file = fixture.object_file.string() + ".replaced-pending";
    write_bytes_file(interrupted_file, "interrupted");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "faramir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_EQ(read_bytes_file(interrupted_file), "interrupted");
    expect_archived_file_matches(fixture.object_file, played_object_bytes, played_mtime);
    EXPECT_EQ(find_account_backups("faramir").size(), 1u);
}

TEST_F(LegacyMigrationArchiveTest, RotstoolLegacyRestoreRefusesIdnumCollisionAfterRenameAndLiveLegacy)
{
    create_player_buckets();
    create_verified_account();
    account::AccountData loaded_account;
    std::string error_message;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &loaded_account, &error_message))
        << error_message;

    // 1. Collision with a renamed account-native character holding the same idnum.
    const char_file_u first = make_legacy_character("boromir", 8503);
    LegacyFixturePaths first_fixture = write_legacy_character_fixture(first);
    const std::filesystem::path versioned_boromir
        = first_fixture.player_file.string() + ".20.1.8503.1700000500.0";
    std::error_code rename_error;
    std::filesystem::rename(first_fixture.player_file, versioned_boromir, rename_error);
    ASSERT_FALSE(rename_error) << rename_error.message();
    first_fixture.player_file = versioned_boromir;

    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "boromir", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::admin_rename_linked_character(
        ".", ACCOUNT_NAME, "boromir", "denethorii", MIGRATED_AT + 10, nullptr, &error_message))
        << error_message;

    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "--unlink", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    const std::string err_one = err.str();
    EXPECT_NE(err_one.find("idnum 8503"), std::string::npos) << err_one;
    EXPECT_NE(err_one.find("denethorii"), std::string::npos) << err_one;
    expect_no_private_canaries(err_one, &loaded_account);
    EXPECT_FALSE(path_exists_no_throw(first_fixture.player_file));

    // Confirm denethorii stayed linked and NO replaced-account-* backup was written on refusal.
    account::AccountData still_linked;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &still_linked, &error_message)) << error_message;
    EXPECT_TRUE(account::account_has_character(still_linked, "denethorii"));
    const std::filesystem::path boromir_archive_dir = legacy_archive::character_archive_directory(".", "boromir");
    std::error_code iter_error;
    const std::filesystem::directory_iterator boromir_end;
    std::filesystem::directory_iterator boromir_it(boromir_archive_dir, iter_error);
    while (!iter_error && boromir_it != boromir_end) {
        const std::filesystem::path entry_path = boromir_it->path();
        const std::filesystem::path entry_filename = entry_path.filename();
        const std::string entry_name = entry_filename.string();
        EXPECT_NE(entry_name.rfind("replaced-account-", 0), 0u) << entry_name;
        boromir_it.increment(iter_error);
    }
    ASSERT_FALSE(iter_error) << iter_error.message();

    // Delete the renamed account-native character so no same-account collision remains.
    ASSERT_TRUE(account::admin_delete_linked_character(
        ".", ACCOUNT_NAME, "denethorii", MIGRATED_AT + 20, nullptr, &error_message))
        << error_message;

    // 2. Cross-account collision with a rival character on a second account.
    ASSERT_TRUE(account::create_account(
        ".", "beta-admin", "beta.owner@example.com", ACCOUNT_PASSWORD, CREATED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::admin_verify_email(
        ".", "beta-admin", "VerifierAdmin", CREATED_AT, nullptr, &error_message))
        << error_message;
    const char_file_u cross_rival = make_legacy_character("eomerii", 8503);
    write_legacy_character_fixture(cross_rival);
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", "beta-admin", "eomerii", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    const std::string err_cross = err.str();
    EXPECT_NE(err_cross.find("idnum 8503"), std::string::npos) << err_cross;
    EXPECT_NE(err_cross.find("eomerii"), std::string::npos) << err_cross;
    EXPECT_EQ(err_cross.find("beta.owner@example.com"), std::string::npos) << err_cross;
    expect_no_private_canaries(err_cross, &loaded_account);

    // Corrupt rival character JSON must fail closed without leaking email.
    const std::filesystem::path cross_rival_json
        = account::account_character_player_path(".", "beta-admin", "eomerii");
    write_bytes_file(cross_rival_json, "{corrupt-json");
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    EXPECT_EQ(err.str().find("beta.owner@example.com"), std::string::npos) << err.str();
    ASSERT_TRUE(account::admin_delete_linked_character(
        ".", "beta-admin", "eomerii", MIGRATED_AT + 30, nullptr, &error_message))
        << error_message;

    // 3. Description text containing "idnum 8503" must NOT cause a false-positive collision,
    // while "idnum 1" inside description above real "idnum 8503" must NOT mask the real collision.
    char_file_u false_pos = make_legacy_character("gandalf", 9999);
    std::snprintf(false_pos.description, sizeof(false_pos.description), "Notes:\nidnum 8503\nEnd.");
    const LegacyFixturePaths rival_fixture = write_legacy_character_fixture(false_pos);
    // Add a real rival with malformed "idnum -abc" to confirm fail-closed parsing.
    const std::filesystem::path malformed_rival = std::filesystem::path("players") / "F-J" / "frodoii";
    write_bytes_file(malformed_rival, "name        frodoii\ndescription \nhello~\nidnum       -abc\nend\n");
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    std::error_code remove_error;
    std::filesystem::remove(malformed_rival, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // Symlink in players/ bucket must fail closed.
    std::error_code cwd_error;
    const std::filesystem::path cwd = std::filesystem::current_path(cwd_error);
    ASSERT_FALSE(cwd_error) << cwd_error.message();
    const std::filesystem::path player_symlink = std::filesystem::path("players") / "F-J" / "fakesymlink";
    std::error_code symlink_error;
    std::filesystem::create_symlink(cwd / rival_fixture.player_file, player_symlink, symlink_error);
    if (!symlink_error) {
        out.str("");
        err.str("");
        EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
            rotstool::EXIT_CODE_FAILURE);
        EXPECT_NE(err.str().find("symlink"), std::string::npos) << err.str();
        std::filesystem::remove(player_symlink, remove_error);
        ASSERT_FALSE(remove_error) << remove_error.message();
    }

    // With only the description-mentioning non-colliding rival present, restore succeeds!
    out.str("");
    err.str("");
    ASSERT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_SUCCESS)
        << err.str();
    expect_archived_file_matches(first_fixture.player_file, first_fixture.player_bytes, first_fixture.player_mtime);
    expect_archived_file_matches(first_fixture.object_file, first_fixture.object_bytes, first_fixture.object_mtime);
    expect_archived_file_matches(first_fixture.exploits_file, first_fixture.exploits_bytes, first_fixture.exploits_mtime);

    // Clean up restored boromir so we can verify real collision detection cases.
    std::filesystem::remove(first_fixture.player_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();
    std::filesystem::remove(first_fixture.object_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();
    std::filesystem::remove(first_fixture.exploits_file, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    // 4. Description "idnum 1" above real "idnum 8503" must STILL refuse restore.
    write_bytes_file(rival_fixture.player_file,
        "name        gandalf\ndescription \nidnum 1\n~\nidnum       8503\nend\n");
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    const std::string err_two = err.str();
    EXPECT_NE(err_two.find("idnum 8503"), std::string::npos) << err_two;
    EXPECT_NE(err_two.find("gandalf"), std::string::npos) << err_two;
    expect_no_private_canaries(err_two, &loaded_account);
    EXPECT_FALSE(path_exists_no_throw(first_fixture.player_file));

    // 5. Collision with a versioned live legacy file holding idnum 8503.
    const std::filesystem::path versioned_rival
        = rival_fixture.player_file.string() + ".20.1.8503.1700000500.0";
    std::filesystem::rename(rival_fixture.player_file, versioned_rival, rename_error);
    ASSERT_FALSE(rename_error) << rename_error.message();
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "restore", "--lib", ".", "boromir" }, out, err),
        rotstool::EXIT_CODE_FAILURE);
    const std::string err_three = err.str();
    EXPECT_NE(err_three.find("idnum 8503"), std::string::npos) << err_three;
    EXPECT_NE(err_three.find("gandalf"), std::string::npos) << err_three;
    expect_no_private_canaries(err_three, &loaded_account);
    EXPECT_FALSE(path_exists_no_throw(first_fixture.player_file));
}

TEST_F(LegacyMigrationArchiveTest, PlayerMenuLinkFailureHidesServerPathsButRecordsAccountError)
{
    create_verified_account();
    account::AccountData loaded_account;
    std::string error_message;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &loaded_account, &error_message))
        << error_message;
    account_errors::clear();
    const char_file_u menu_char = make_legacy_character("legolas", 8504);
    const LegacyFixturePaths menu_fixture = write_legacy_character_fixture(menu_char);
    index_legacy_character(menu_char, menu_fixture.player_file);

    // Block archive directory creation so admin_link_and_migrate_character fails with a path detail.
    write_bytes_file("legacy_archive", "blocker");

    descriptor_data descriptor = make_account_menu_descriptor();
    TestDescriptorRelease descriptor_release(&descriptor);

    char link_choice[] = "3";
    nanny(&descriptor, link_choice);
    char name_input[] = "legolas";
    nanny(&descriptor, name_input);

    descriptor.output[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    testing::internal::CaptureStderr();
    char password_input[] = "CanaryPw1";
    nanny(&descriptor, password_input);
    const std::string stderr_output = testing::internal::GetCapturedStderr();
    expect_no_private_canaries(stderr_output, &loaded_account);

    const std::string player_output = descriptor.output;
    EXPECT_NE(player_output.find("That character could not be linked right now. Please contact an immortal."),
        std::string::npos)
        << player_output;
    EXPECT_EQ(player_output.find("legacy_archive"), std::string::npos) << player_output;
    EXPECT_EQ(player_output.find("not a directory"), std::string::npos) << player_output;
    expect_no_private_canaries(player_output, &loaded_account, EmailCheck::Skip);

    const std::vector<account_errors::Entry> recorded = account_errors::recent(5);
    ASSERT_FALSE(recorded.empty());
    EXPECT_EQ(recorded[0].source, account_errors::Source::Migration);
    EXPECT_EQ(recorded[0].account, ACCOUNT_NAME);
    EXPECT_EQ(recorded[0].character, "legolas");
    EXPECT_NE(recorded[0].reason.find("legacy_archive"), std::string::npos) << recorded[0].reason;
    expect_no_private_canaries(recorded[0].reason, &loaded_account);

    expect_archived_file_matches(menu_fixture.player_file, menu_fixture.player_bytes, menu_fixture.player_mtime);
    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded, &error_message)) << error_message;
    EXPECT_FALSE(account::account_has_character(reloaded, "legolas"));
}
