#include "../account_management.h"
#include "../db.h"
#include "../exploits_json.h"
#include "../objects_json.h"
#include "../owned_character.h"
#include "../utils.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

extern struct player_index_element* player_table;
void save_player(struct char_data* ch, int load_room, int index_pos);

namespace {

constexpr const char* ACCOUNT_NAME = "alpha-admin";
constexpr const char* ACCOUNT_EMAIL = "player@example.com";
constexpr const char* ACCOUNT_PASSWORD = "ValidPass1";
constexpr const char* LEGACY_PASSWORD = "LegacyPw1";
constexpr long CREATED_AT = 1700010000;
constexpr long MIGRATED_AT = 1700020000;

// Creates path (and parents); aborts the test if directory creation fails.
void create_directory_checked(const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::create_directories(path, error);
    ASSERT_FALSE(error) << "Failed to create directory " << path << ": " << error.message();
}

// Creates parent directories as needed and writes bytes to path; aborts the test on open or write failure.
void write_bytes_file(const std::filesystem::path& path, std::string_view bytes)
{
    const std::filesystem::path parent_dir = path.parent_path();
    create_directory_checked(parent_dir);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << "Failed to open fixture file for writing: " << path;
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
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

char_file_u make_legacy_character(const char* name, long idnum = 4242)
{
    char_file_u stored {};
    std::snprintf(stored.name, sizeof(stored.name), "%s", name);
    std::snprintf(stored.title, sizeof(stored.title), "%s", "the Legacy Tester");
    std::snprintf(stored.description, sizeof(stored.description), "%s", "A legacy character fixture.");
    stored.sex = 1;
    stored.race = RACE_HUMAN;
    stored.bodytype = 1;
    stored.level = 12;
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
    stored.profs.prof_level[PROF_WARRIOR] = 12;
    return stored;
}

std::string make_valid_object_bytes()
{
    objects_json::ObjectSaveData object_data;
    object_data.rent.rentcode = RENT_CRASH;
    object_data.objects.push_back(objects_json::ObjectRecord {});
    object_data.objects[0].item_number = 1234;
    object_data.objects[0].wear_pos = WEAR_HEAD;

    std::string error_message;
    std::string bytes;
    EXPECT_TRUE(objects_json::object_save_data_to_binary(object_data, &bytes, &error_message))
        << error_message;
    return bytes;
}

std::string make_valid_exploit_bytes()
{
    exploit_record record {};
    record.type = EXPLOIT_LEVEL;
    std::snprintf(record.chtime, sizeof(record.chtime), "%s", "Mon Jan  1 00:00:00 2024");
    std::snprintf(record.chVictimName, sizeof(record.chVictimName), "%s", "level");
    record.iVictimLevel = 10;
    record.iKillerLevel = 0;
    record.iIntParam = 12;

    std::string error_message;
    std::string bytes;
    EXPECT_TRUE(exploits_json::exploit_records_to_binary({ record }, &bytes, &error_message))
        << error_message;
    return bytes;
}

// Paths and original bytes of a seeded legacy character fixture.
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
};

// Seeds legacy player, object, and exploit files for stored under the current working directory
// and returns their paths and raw written bytes.
LegacyFixturePaths write_legacy_character_fixture(const char_file_u& stored)
{
    LegacyFixturePaths result;
    const std::string name = stored.name;
    const std::string bucket = account::account_bucket_for_name(name);
    const std::filesystem::path players_dir = std::filesystem::path("players") / bucket;
    const std::filesystem::path plrobjs_dir = std::filesystem::path("plrobjs") / bucket;
    const std::filesystem::path exploits_dir = std::filesystem::path("exploits") / bucket;
    create_directory_checked(players_dir);
    create_directory_checked(plrobjs_dir);
    create_directory_checked(exploits_dir);

    {
        ScopedPlayerTableReset index_scope;
        const int index = create_entry(name.c_str());
        EXPECT_GE(index, 0) << "Expected create_entry to register legacy character " << name;
        if (index >= 0) {
            player_table[index].level = stored.level;
            player_table[index].race = stored.race;
            player_table[index].idnum = stored.specials2.idnum;
            player_table[index].log_time = stored.last_logon;
            player_table[index].flags = stored.specials2.act;

            owned_character character;
            char_file_u mutable_store = stored;
            store_to_char(&mutable_store, character);

            descriptor_data descriptor {};
            std::snprintf(descriptor.pwd, sizeof(descriptor.pwd), "%s", LEGACY_PASSWORD);
            std::snprintf(descriptor.host, sizeof(descriptor.host), "%s", "test-host.example");
            character->desc = &descriptor;

            save_player(character, stored.specials2.load_room, 0);
            const std::filesystem::path generated_path = player_table[0].ch_file;
            result.player_bytes = read_bytes_file(generated_path);
            result.player_file = account::legacy_player_file_path(".", name);
            if (generated_path != result.player_file) {
                write_bytes_file(result.player_file, result.player_bytes);
                std::error_code remove_error;
                std::filesystem::remove(generated_path, remove_error);
                EXPECT_FALSE(remove_error)
                    << "Failed to remove duplicate legacy player file " << generated_path
                    << ": " << remove_error.message();
            }
        }
    }

    result.object_bytes = make_valid_object_bytes();
    result.object_file = account::legacy_object_file_path(".", name);
    write_bytes_file(result.object_file, result.object_bytes);

    result.exploits_bytes = make_valid_exploit_bytes();
    result.exploits_file = account::legacy_exploits_file_path(".", name);
    write_bytes_file(result.exploits_file, result.exploits_bytes);

    return result;
}

// Creates and verifies the file-scope test account (ACCOUNT_NAME / ACCOUNT_EMAIL).
void create_verified_account()
{
    std::string error_message;
    ASSERT_TRUE(account::create_account(".", ACCOUNT_NAME, ACCOUNT_EMAIL, ACCOUNT_PASSWORD, CREATED_AT, nullptr, &error_message))
        << error_message;
    ASSERT_TRUE(account::admin_verify_email(".", ACCOUNT_NAME, "VerifierAdmin", CREATED_AT, nullptr, &error_message))
        << error_message;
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

TEST_F(LegacyMigrationArchiveTest, LegacyConversionDeletesOriginalPlayerObjectAndExploitFiles)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("aragorn");
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    account::AccountData linked_account;
    account::CharacterMigrationData migration;
    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "aragorn", MIGRATED_AT, &linked_account, &migration, &error_message))
        << error_message;

    EXPECT_TRUE(account::account_has_character(linked_account, "aragorn"))
        << "Expected aragorn to be linked to " << ACCOUNT_NAME << " after conversion.";
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file))
        << "Legacy pin: conversion deletes the original legacy player file.";
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file))
        << "Legacy pin: conversion deletes the original legacy object file.";
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file))
        << "Legacy pin: conversion deletes the original legacy exploits file.";
    EXPECT_FALSE(path_exists_no_throw("legacy_archive"))
        << "Legacy pin: no archive directory is created before archiving is implemented.";
}

TEST_F(LegacyMigrationArchiveTest, LegacyAdminLinkDeletesFilesBeforeAccountWriteFails)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("boromir");
    const LegacyFixturePaths fixture = write_legacy_character_fixture(stored);

    // Place a directory at account.json.tmp so write_account_file fails portably even under root.
    const std::string account_path = account::account_file_path(".", ACCOUNT_EMAIL);
    const std::filesystem::path account_tmp_conflict = account_path + ".tmp";
    create_directory_checked(account_tmp_conflict);

    std::string error_message;
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "boromir", MIGRATED_AT, nullptr, nullptr, &error_message))
        << "Expected link/migrate to fail when account.json.tmp is blocked by a directory.";

    account::AccountData reloaded_account;
    ASSERT_TRUE(account::read_account_file(".", ACCOUNT_NAME, &reloaded_account, &error_message))
        << error_message;
    EXPECT_FALSE(account::account_has_character(reloaded_account, "boromir"))
        << "Legacy pin: the account write failed, so boromir is not linked.";
    EXPECT_FALSE(path_exists_no_throw(fixture.player_file))
        << "Legacy pin: convert-then-link already deleted the legacy player file before account.json failed.";
    EXPECT_FALSE(path_exists_no_throw(fixture.object_file))
        << "Legacy pin: convert-then-link already deleted the legacy object file before account.json failed.";
    EXPECT_FALSE(path_exists_no_throw(fixture.exploits_file))
        << "Legacy pin: convert-then-link already deleted the legacy exploits file before account.json failed.";
}

TEST_F(LegacyMigrationArchiveTest, LegacySecondLinkAfterConversionIsRefused)
{
    create_verified_account();
    const char_file_u stored = make_legacy_character("faramir");
    write_legacy_character_fixture(stored);

    std::string error_message;
    ASSERT_TRUE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "faramir", MIGRATED_AT, nullptr, nullptr, &error_message))
        << error_message;

    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ".", ACCOUNT_NAME, "faramir", MIGRATED_AT + 1, nullptr, nullptr, &error_message))
        << "A second link/migrate call after conversion must be refused.";
}
