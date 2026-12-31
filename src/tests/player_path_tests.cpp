/* player_path_tests.cpp: where the running game keeps each player's files. */

#include "../account_management.h"
#include "../db.h"
#include "../handler.h"
#include "../owned_character.h"
#include "../structs.h"
#include "../utils.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

void build_directory(const char* TheDir);
void build_player_index(void);
bool save_player(struct char_data* ch, int load_room, int index_pos);

namespace {

namespace fs = std::filesystem;

struct NameCase {
    std::string name; // Name as a caller passes it.
    std::string folder; // Folder of its files.
    std::string stored; // Name of its files.
};

// Returns every letter in both cases, and names that start outside A-Z.
std::vector<NameCase> name_cases()
{
    const std::vector<std::pair<std::string, std::string>> ranges = {
        { "abcde", "A-E" }, { "fghij", "F-J" }, { "klmno", "K-O" }, { "pqrst", "P-T" },
        { "uvwxyz", "U-Z" }
    };
    std::vector<NameCase> cases;
    for (const std::pair<std::string, std::string>& range : ranges) {
        for (const char letter : range.first) {
            const std::string stored = letter + std::string("bc");
            const char capital = static_cast<char>(letter - 'a' + 'A');
            cases.push_back({ stored, range.second, stored });
            cases.push_back({ capital + std::string("Bc"), range.second, stored });
        }
    }

    for (const char* name : { "9lives", "_x", "-x", "#12", "@x", "[x", "`x", "{x", "\xC3\x89owyn",
             "\xE9owyn" }) {
        cases.push_back({ name, "ZZZ", name });
    }
    return cases;
}

// Creates <store>/<folder> for every folder the game uses.
void create_folders(const std::string& store)
{
    for (const char* folder : { "A-E", "F-J", "K-O", "P-T", "U-Z", "ZZZ" }) {
        std::error_code error;
        fs::create_directories(fs::path(store) / folder, error);
        ASSERT_FALSE(error) << error.message();
    }
}

// Writes text to path.
void write_file(const fs::path& path, std::string_view text)
{
    std::ofstream output(path, std::ios::binary);
    output << text;
    ASSERT_TRUE(output.good()) << path;
}

} // namespace

TEST(PlayerPaths, EveryNameHasOneFolderForAllItsFiles)
{
    for (const NameCase& name_case : name_cases()) {
        SCOPED_TRACE(name_case.name);
        const std::string tail = name_case.folder + "/" + name_case.stored;

        EXPECT_EQ(account::account_bucket_for_name(name_case.name), name_case.folder);
        EXPECT_EQ(account::legacy_player_file_path("lib", name_case.name), "lib/players/" + tail);
        EXPECT_EQ(
            account::legacy_object_file_path("lib", name_case.name), "lib/plrobjs/" + tail + ".obj");
        EXPECT_EQ(account::legacy_exploits_file_path("lib", name_case.name),
            "lib/exploits/" + tail + ".exploits");

        char path[100] = "unset";
        EXPECT_EQ(Crash_get_filename(name_case.name.c_str(), path), 1);
        EXPECT_EQ(path, "plrobjs/" + tail + ".obj");
        EXPECT_EQ(get_char_directory(name_case.name.c_str(), path), 1);
        EXPECT_EQ(path, "/" + name_case.folder + "/");
    }
}

TEST(PlayerPaths, OnlyTheAccountPathsTrimANameFirst)
{
    EXPECT_EQ(account::account_bucket_for_name(" \tBob\n"), "A-E");
    EXPECT_EQ(account::legacy_object_file_path("lib", " Bob "), "lib/plrobjs/A-E/bob.obj");

    char path[100] = "unset";
    EXPECT_EQ(Crash_get_filename(" Bob", path), 1);
    EXPECT_STREQ(path, "plrobjs/ZZZ/ bob.obj");
    EXPECT_EQ(get_char_directory(" Bob", path), 1);
    EXPECT_STREQ(path, "/ZZZ/");
}

TEST(PlayerPaths, AnEmptyNameLeavesTheCallersBufferAlone)
{
    EXPECT_EQ(account::account_bucket_for_name(""), "ZZZ");
    EXPECT_EQ(account::account_bucket_for_name(" "), "ZZZ");

    char path[100] = "unset";
    EXPECT_EQ(Crash_get_filename("", path), 0);
    EXPECT_STREQ(path, "unset");
    EXPECT_EQ(get_char_directory("", path), 0);
    EXPECT_STREQ(path, "unset");
}

TEST(PlayerPaths, DeletingExploitsRemovesOnlyThatNamesFile)
{
    const rots_tests::TemporaryWorkingDirectory directory;
    create_folders("exploits");
    for (const NameCase& name_case : name_cases()) {
        const fs::path file
            = fs::path("exploits") / name_case.folder / (name_case.stored + ".exploits");
        const fs::path neighbour
            = fs::path("exploits") / name_case.folder / (name_case.stored + "x.exploits");
        write_file(file, "trophies");
        write_file(neighbour, "trophies");

        EXPECT_EQ(delete_exploits_file(name_case.name.c_str()), 1);
        std::error_code error;
        EXPECT_FALSE(fs::exists(file, error)) << name_case.name;
        EXPECT_TRUE(fs::exists(neighbour, error)) << name_case.name;
    }
}

TEST(PlayerPaths, SavingWritesTheVersionedFileInTheNamesFolder)
{
    const rots_tests::TemporaryWorkingDirectory directory;
    create_folders("players");
    for (const NameCase& name_case : name_cases()) {
        SCOPED_TRACE(name_case.name);
        const ScopedPlayerTableReset player_table_reset;
        char table_name[] = "indexed";
        create_entry(table_name);
        ASSERT_EQ(top_of_p_table, 0);
        player_table[0].level = 12;
        player_table[0].race = 1;
        player_table[0].idnum = 4242;
        player_table[0].log_time = 1700000100;
        player_table[0].flags = 3;

        char_file_u stored_character { };
        std::snprintf(
            stored_character.name, sizeof(stored_character.name), "%s", name_case.name.c_str());
        stored_character.level = 12;
        owned_character character;
        store_to_char(&stored_character, character);
        descriptor_data descriptor { };
        character->desc = &descriptor;
        save_player(character, 3001, 0);
        character->desc = nullptr;

        const std::string path = "players/" + name_case.folder + "/" + name_case.stored
            + ".12.1.4242.1700000100.3";
        EXPECT_EQ(player_table[0].ch_file, path);
        std::error_code error;
        EXPECT_TRUE(fs::is_regular_file(path, error));
    }
}

TEST(PlayerPaths, TheBootIndexesTheLetterFoldersInOrderAndSkipsDeletedCharacters)
{
    const rots_tests::TemporaryWorkingDirectory directory;
    create_folders("players");
    const std::vector<std::string> names { "bob", "frodo", "kili", "tom", "zed" };
    for (const std::string& name : names) {
        // Level 30 keeps the boot from deleting the character as idle.
        const std::string file = name + ".30.1.77.1700000000.0";
        write_file("players/" + account::account_bucket_for_name(name) + "/" + file, "saved");
    }
    write_file("players/ZZZ/amy.30.1.77.1700000000.0", "deleted");

    const ScopedPlayerTableReset player_table_reset;
    build_player_index();
    ASSERT_EQ(top_of_p_table, 4);
    for (std::size_t index = 0; index < names.size(); ++index) {
        const std::string folder = account::account_bucket_for_name(names[index]);
        EXPECT_EQ(player_table[index].name, names[index]);
        EXPECT_EQ(player_table[index].ch_file,
            "players/" + folder + "/" + names[index] + ".30.1.77.1700000000.0");
    }
}

// The offline importers and the archive refuse a name with an empty number. The game takes it.
TEST(PlayerPaths, TheBootIndexPrefersAVersionedFileEvenWithEmptyNumbers)
{
    struct VersionCase {
        std::string version; // What follows the name.
        int idnum = 0; // ID the index takes from it.
    };
    for (const VersionCase& version_case : std::vector<VersionCase> { { ".30.1.77.1700000000.0", 77 },
             { "..2.77.4.5", 77 }, { ".1..77.4.5", 77 }, { ".1.2..4.5", 0 }, { ".1.2.77..5", 77 },
             { "..5.3.77.12", 3 }, { ".....5", 0 } }) {
        const rots_tests::TemporaryWorkingDirectory directory;
        create_folders("players");
        write_file("players/A-E/bob", "flat");
        write_file("players/A-E/bob" + version_case.version, "versioned");
        const ScopedPlayerTableReset player_table_reset;
        build_directory("players/A-E/");
        ASSERT_EQ(top_of_p_table, 0) << version_case.version;
        EXPECT_STREQ(player_table[0].name, "bob");
        EXPECT_EQ(player_table[0].idnum, version_case.idnum) << version_case.version;
    }

    // A file that only looks like a version neither stops the boot nor takes the flat one's place.
    for (const std::string version : { ".1.2.77.4.", ".x.2.77.4.5", ".1.2.77.4", ".1.2.77.4.5.6",
             ".1.2.77.4.-5", ".bak" }) {
        const rots_tests::TemporaryWorkingDirectory directory;
        create_folders("players");
        write_file("players/A-E/bob", "flat");
        write_file("players/A-E/bob" + version, "not a version");
        const ScopedPlayerTableReset player_table_reset;
        build_directory("players/A-E/");
        ASSERT_EQ(top_of_p_table, 0) << version;
        EXPECT_STREQ(player_table[0].ch_file, "players/A-E/bob") << version;
    }
}

TEST(PlayerPaths, MigrationFindsAVersionedFileEvenWithEmptyNumbers)
{
    struct VersionCase {
        std::string version; // What follows the name.
        bool found = false; // The migration reads the file.
    };
    for (const VersionCase& version_case : std::vector<VersionCase> {
             { ".30.1.77.1700000000.0", true }, { "..2.77.4.5", true }, { ".1..77.4.5", true },
             { ".1.2..4.5", true }, { ".1.2.77..5", true }, { "..5.3.77.12", true },
             { ".....5", true }, { ".1.2.77.4.", false },
             { ".x.2.77.4.5", false }, { ".1.2.77.4", false }, { ".1.2.77.4.5.6", false },
             { ".1.2.77.4.-5", false }, { ".bak", false } }) {
        const rots_tests::TemporaryWorkingDirectory directory;
        create_folders("players");
        const std::string path = "players/A-E/bob" + version_case.version;
        write_file(path, "not a player file");
        const ScopedPlayerTableReset player_table_reset;

        std::string error_message;
        EXPECT_FALSE(account::migrate_legacy_character_by_name(
            ".", "nobody", "bob", 1700000000, nullptr, &error_message));
        const bool missing = error_message.find("Failed to open legacy file") != std::string::npos;
        EXPECT_EQ(!missing, version_case.found) << version_case.version << ": " << error_message;
    }
}
