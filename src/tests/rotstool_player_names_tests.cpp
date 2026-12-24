/* rotstool_player_names_tests.cpp: which names rotstool's commands find in a lib. */

#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rotstool_command.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Gives each case an empty folder to use as a lib.
struct ScratchLib {
    ScratchLib()
    {
        std::error_code error;
        fs::permissions(".", fs::perms::owner_all, error);
        EXPECT_FALSE(error) << error.message();
        fs::create_directory("lib", error);
        EXPECT_FALSE(error) << error.message();
        root = fs::current_path(error) / "lib";
        EXPECT_FALSE(error) << error.message();
    }

    // Writes text to a file under the lib, creating its folders.
    void write(const fs::path& relative_path, std::string_view text) const
    {
        const fs::path path = root / relative_path;
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream output(path, std::ios::binary);
        output << text;
        ASSERT_TRUE(output.good()) << path;
    }

    // Owns the working directory that holds the lib.
    rots_tests::TemporaryWorkingDirectory directory;
    // The lib's absolute path.
    fs::path root;
};

// Returns a legacy player file for name.
std::string player_text(const std::string& name, const std::string& idnum)
{
    return "#player\nname        " + name + "\nidnum       " + idnum + "\nend\n";
}

// What one run of a command returned and wrote.
struct RunResult {
    int status = 0;
    std::string out;
    std::string err;
};

RunResult run_command(const std::vector<std::string>& arguments)
{
    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(arguments, out, err);
    return { status, out.str(), err.str() };
}

// Runs rotstool legacy restore for the archived character aragorn, whose file name and text hold
// idnum.
RunResult run_restore(const ScratchLib& scratch, const std::string& idnum)
{
    scratch.write("legacy_archive/A-E/aragorn/1700000000-1/players/aragorn.20.1." + idnum
            + ".1700000000.0",
        player_text("Aragorn", idnum));
    return run_command({ "legacy", "restore", "--lib", scratch.root.string(), "aragorn" });
}

// Like run_restore(), but returns the refusal, or nothing when the command succeeded.
std::string restore_aragorn(const ScratchLib& scratch, const std::string& idnum)
{
    const RunResult result = run_restore(scratch, idnum);
    if (result.status == rotstool::EXIT_CODE_SUCCESS) {
        return { };
    }
    return "refused: " + result.err;
}

// Runs rotstool fixtures write for one character of the account at email.
RunResult write_fixture(
    const ScratchLib& scratch, const std::string& email, const std::string& name)
{
    std::ofstream spec("spec.json", std::ios::binary | std::ios::trunc);
    spec << R"({ "account": { "email": ")" << email << R"(", "password": "Writer1pass" },)"
         << R"( "characters": [ { "name": ")" << name << R"(", "race": "human", "sex": "male",)"
         << R"( "class": "warrior", "level": 5, "load_room": 1101 } ] })";
    spec.close();
    EXPECT_TRUE(spec.good());
    return run_command({ "fixtures", "write", "--lib", scratch.root.string(), "--random-seed", "1",
        "spec.json" });
}

// Like write_fixture(), but returns the character's new ID as text, or the refusal.
std::string fixture_idnum(
    const ScratchLib& scratch, const std::string& email, const std::string& name)
{
    const RunResult result = write_fixture(scratch, email, name);
    if (result.status != rotstool::EXIT_CODE_SUCCESS) {
        return "refused: " + result.err;
    }

    const std::size_t name_end = result.out.find('\t');
    const std::size_t idnum_end = result.out.find('\t', name_end + 1);
    return result.out.substr(name_end + 1, idnum_end - name_end - 1);
}

} // namespace

TEST(RotstoolPlayerNames, RestoreChecksNoIdInANameWithGapsOrLettersForNumbers)
{
    struct NameCase {
        std::string file; // Name in players/F-J.
        std::string text_idnum; // ID written inside the file.
        bool collides = false; // The restore of ID 99 is refused.
    };
    const std::vector<NameCase> cases = {
        { "gimli.1.2.99.4.5", "7", true },
        { "Gimli.1.2.99.4.5", "7", true },
        { "gimli.1.2.7.4.5", "99", true },
        { "gimli.1.2.0.4.5", "7", false },
        { "gimli.1.2.0.4.5", "99", true },
        { "gimli.1.2.99999999999999999999.4.5", "7", false },
        { "gimli.1.2.99999999999999999999.4.5", "99", true },
        { "gimli", "99", true },
        { "gimli", "7", false },
        // Names with gaps or letters for numbers are not read at all.
        { "gimli..2.99.4.5", "99", false },
        { "gimli.1.2.99.4.", "99", false },
        { "gimli.x.y.99.z.w", "99", false },
        { "gimli.1.2.99.4", "99", true },
        { "gimli.1.2.99.4.5.6", "99", true },
        { "gimli.bak", "99", true },
    };
    for (const NameCase& name_case : cases) {
        const ScratchLib scratch;
        scratch.write(fs::path("players/F-J") / name_case.file,
            player_text("Gimli", name_case.text_idnum));
        const std::string refusal = restore_aragorn(scratch, "99");
        const bool names_gimli
            = refusal.find("live legacy character 'gimli'") != std::string::npos;
        EXPECT_EQ(names_gimli, name_case.collides) << name_case.file << ": " << refusal;
        EXPECT_EQ(refusal.empty(), !name_case.collides) << name_case.file << ": " << refusal;
    }
}

TEST(RotstoolPlayerNames, RestoreReadsAnIdOnlyAsLargeAsTheHostsLong)
{
    const ScratchLib scratch;
    scratch.write("players/F-J/gimli.1.2.3000000000.4.5", player_text("Gimli", "7"));
    scratch.write("legacy_archive/A-E/aragorn/1700000000-1/players/aragorn.1.2.3000000000.4.5",
        player_text("Aragorn", "99"));
    const std::string refusal = restore_aragorn(scratch, "99");
    const bool id_fits = std::numeric_limits<long>::max() > 3000000000LL;
    EXPECT_EQ(refusal.find("idnum 3000000000") != std::string::npos, id_fits) << refusal;
}

TEST(RotstoolPlayerNames, FixturesCountTheIdOfEverySixPartName)
{
    const std::string first = "9000001";
    const std::string next = "9000043";
    const std::vector<std::pair<std::string, std::string>> cases = {
        { "bob.1.2.9000042.4.5", next },
        // The game's index reads the ID whatever the other parts hold.
        { "bob..2.9000042.4.5", next },
        { "bob.1.2.9000042.4.", next },
        { "bob.x.y.9000042.z.w", next },
        { "bob.1.2.0.4.5", first },
        { "bob.1.2.-9000042.4.5", first },
        { "bob.1.2.9000042x.4.5", first },
        { "bob.1.2.9223372036854775808x.4.5", first },
        { "bob.1.2..4.5", first },
        { "bob.1.2.9000042.4", first },
        { "bob.1.2.9000042.4.5.6", first },
    };
    for (const std::pair<std::string, std::string>& name_case : cases) {
        const ScratchLib scratch;
        scratch.write(fs::path("players/A-E") / name_case.first, "");
        EXPECT_EQ(fixture_idnum(scratch, "writer@example.com", "Zed"), name_case.second)
            << name_case.first;
        const std::string taken = fixture_idnum(scratch, "second@example.com", "Bob");
        EXPECT_NE(taken.find("already exists in the lib"), std::string::npos)
            << name_case.first << ": " << taken;
    }

    for (const std::string idnum : { "2147483647", "9223372036854775807", "9223372036854775808",
             "99999999999999999999" }) {
        const ScratchLib scratch;
        scratch.write("players/A-E/bob.1.2." + idnum + ".4.5", "");
        const std::string refusal = fixture_idnum(scratch, "writer@example.com", "Zed");
        EXPECT_NE(refusal.find("ID range is exhausted"), std::string::npos)
            << idnum << ": " << refusal;
    }
}

TEST(RotstoolPlayerNames, FixturesNeverReuseTheIdInsideAPlayerFile)
{
    struct FileCase {
        std::string file; // Path under the lib.
        std::string text; // Contents.
        std::string idnum; // ID a new character must get, or empty for a refusal.
        std::string refusal; // Part of the refusal's message.
    };
    const std::string unreadable = "The idnum in a legacy player file could not be read.";
    const std::string exhausted = "ID range is exhausted";
    const std::vector<FileCase> cases = {
        { "players/A-E/bob", player_text("Bob", "9000001"), "9000002" },
        { "players/A-E/bob", player_text("Bob", "9000042"), "9000043" },
        { "players/ZZZ/bob", player_text("Bob", "9000042"), "9000043" },
        { "players/A-E/bob", player_text("Bob", "42"), "9000001" },
        { "players/A-E/bob", player_text("Bob", "-9000042"), "9000001" },
        { "players/A-E/bob", "", "9000001" },
        // A character takes the ID in its file when it is loaded, whatever the name says.
        { "players/A-E/bob.1.2.9000042.4.5", player_text("Bob", "9000050"), "9000051" },
        { "players/A-E/bob.1.2.9000050.4.5", player_text("Bob", "9000042"), "9000051" },
        { "players/A-E/bob.1.2.0.4.5", player_text("Bob", "9000042"), "9000043" },
        { "players/A-E/bob.bak", player_text("Bob", "9000042"), "9000043" },
        { "players/A-E/bob.1.2.9000042.4.5", player_text("Bob", "unknown"), "", unreadable },
        { "players/A-E/bob.bak", "notes", "", unreadable },
        { "players/A-E/bob", player_text("Bob", "unknown"), "", unreadable },
        { "players/A-E/bob", "#player\nname        Bob\nend\n", "", unreadable },
        { "players/A-E/bob", " \t\r\n\n", "", unreadable },
        { "players/A-E/bob", "description\nnever closed\nidnum       9000001\nend\n", "", unreadable },
        { "players/A-E/bob", player_text("Bob", "99999999999999999999"), "", unreadable },
        { "players/ZZZ/bob", "{ damaged", "", unreadable },
        { "players/A-E/bob", player_text("Bob", "2147483647"), "", exhausted },
        { "players/A-E/bob", player_text("Bob", "9223372036854775807"), "", exhausted },
    };
    for (const FileCase& file_case : cases) {
        const ScratchLib scratch;
        scratch.write(file_case.file, file_case.text);
        const std::string idnum = fixture_idnum(scratch, "writer@example.com", "Zed");
        std::error_code error;
        const bool written = fs::exists(scratch.root / "accounts", error);
        if (file_case.idnum.empty()) {
            EXPECT_NE(idnum.find(file_case.refusal), std::string::npos)
                << file_case.text << ": " << idnum;
            EXPECT_FALSE(written) << file_case.text;
        } else {
            EXPECT_EQ(idnum, file_case.idnum) << file_case.file << ": " << file_case.text;
        }
    }
}

TEST(RotstoolPlayerNames, FixturesCountTheIdInADeletedCharactersJsonCopy)
{
    rots::persistence_dto::CharacterRecord record;
    record.name = "Bob";
    record.persistent_id = rots::domain_ids::PersistentId { std::uint64_t { 9000042 } };
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(record);
    ASSERT_TRUE(encoded);
    const ScratchLib scratch;
    scratch.write("players/ZZZ/bob", *encoded.value());
    EXPECT_EQ(fixture_idnum(scratch, "writer@example.com", "Zed"), "9000043");
}

TEST(RotstoolPlayerNames, FixturesTakeOnlyTheNameOfAFolderAmongPlayerFiles)
{
    const ScratchLib scratch;
    std::error_code error;
    fs::create_directories(scratch.root / "players/A-E/bob", error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(fixture_idnum(scratch, "writer@example.com", "Zed"), "9000001");
}

TEST(RotstoolPlayerNames, FixturesRefuseNamesAndEmailsThatThePlayerImportRefuses)
{
    struct IdentityCase {
        std::string email;
        std::string name;
        bool accepted = false;
    };
    const std::vector<IdentityCase> cases = {
        { "writer@example.com", "Con", false },
        { "writer@example.com", "aux", false },
        { "writer@example.com", "Nul", false },
        { "writer@example.com", "Prn", false },
        { "con.smith@example.com", "Zed", false },
        { "NUL.x@example.com", "Zed", false },
        { "com0.x@example.com", "Zed", false },
        { "lpt1.x@example.com", "Zed", false },
        { "writer@example.com", "Conan", true },
        { "con@example.com", "Zed", true },
        { "console.x@example.com", "Zed", true },
    };
    for (const IdentityCase& identity_case : cases) {
        SCOPED_TRACE(identity_case.email + " " + identity_case.name);
        const ScratchLib scratch;
        const std::string idnum = fixture_idnum(scratch, identity_case.email, identity_case.name);
        std::error_code error;
        EXPECT_EQ(fs::exists(scratch.root / "accounts", error), identity_case.accepted);
        if (identity_case.accepted) {
            EXPECT_EQ(idnum, "9000001");
        } else {
            EXPECT_NE(idnum.find("Some systems cannot store"), std::string::npos) << idnum;
        }
    }
}

TEST(RotstoolPlayerNames, FixturesFileAnAccountUnderItsFirstCharacter)
{
    const std::vector<std::pair<std::string, std::string>> cases = {
        { "eve@example.com", "A-E" }, { "Frank@example.com", "F-J" }, { "olga@example.com", "K-O" },
        { "tom@example.com", "P-T" }, { "Zoe@example.com", "U-Z" }, { "9x@example.com", "ZZZ" },
        { "_x@example.com", "ZZZ" }
    };
    for (const std::pair<std::string, std::string>& name_case : cases) {
        const ScratchLib scratch;
        const std::string idnum = fixture_idnum(scratch, name_case.first, "Zed");
        EXPECT_EQ(idnum, "9000001") << name_case.first;
        std::error_code error;
        EXPECT_TRUE(fs::is_directory(scratch.root / "accounts" / name_case.second, error))
            << name_case.first;

        // The restore command looks for the account's files in the same folder.
        EXPECT_EQ(restore_aragorn(scratch, "99"), "") << name_case.first;
    }
}

namespace {

// One entry of a lib under test.
struct LibEntry {
    enum class Type { FILE,
        FOLDER,
        LINK, // To a legacy player file for Gimli that holds ID_IN_USE.
        FOLDER_LINK, // To a folder holding a file called gimli like that one.
        HUGE_FILE }; // One byte over the size limit, all of them zero.
    std::string path; // Relative to the lib.
    std::string text; // Contents of a FILE.
    Type type = Type::FILE;
};

// The ID that the restored character has. A lib that uses it already must refuse the restore.
const std::string ID_IN_USE = "9000042";
const std::string RESTORED = "restored";

// Writes the entries of one case. Returns false when the host does not allow links.
bool build_lib(const ScratchLib& scratch, const std::vector<LibEntry>& entries)
{
    for (const LibEntry& entry : entries) {
        const fs::path path = scratch.root / entry.path;
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        EXPECT_FALSE(error) << error.message();
        switch (entry.type) {
        case LibEntry::Type::FILE:
            scratch.write(entry.path, entry.text);
            break;
        case LibEntry::Type::FOLDER:
            fs::create_directory(path, error);
            EXPECT_FALSE(error) << error.message();
            break;
        case LibEntry::Type::LINK:
        case LibEntry::Type::FOLDER_LINK:
            scratch.write("elsewhere/gimli", player_text("Gimli", ID_IN_USE));
            if (entry.type == LibEntry::Type::LINK) {
                fs::create_symlink(scratch.root / "elsewhere/gimli", path, error);
            } else {
                fs::create_directory_symlink(scratch.root / "elsewhere", path, error);
            }
            if (error) {
                return false;
            }
            break;
        case LibEntry::Type::HUGE_FILE:
            scratch.write(entry.path, "");
            fs::resize_file(path, 1024 * 1024 + 1, error);
            EXPECT_FALSE(error) << error.message();
            break;
        }
    }
    return true;
}

// Returns a character's JSON file.
std::string character_json(const std::string& name, std::uint64_t idnum)
{
    rots::persistence_dto::CharacterRecord record;
    record.name = name;
    record.persistent_id = rots::domain_ids::PersistentId { idnum };
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(record);
    EXPECT_TRUE(encoded);
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

// Returns the record of the account other@example.com, or of one without an email, that lists gimli
// and stores the character at character_path.
std::string gimli_account(const std::string& character_path,
    const std::string& email = "other@example.com")
{
    rots::persistence_dto::AccountRecord record;
    record.schema_version = 1;
    record.account_name = "other";
    record.normalized_email = email;
    record.characters = { "gimli" };
    record.character_links.push_back(
        { "gimli", character_path, "gimli.objects.json", "gimli.exploits.json" });
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_account(record);
    EXPECT_TRUE(encoded);
    if (!encoded) {
        return { };
    }
    return *encoded.value();
}

} // namespace

// What both commands do with one odd lib. fixtures write must give a new character an ID that is
// not in use, and legacy restore must refuse to bring back a character whose ID is.
TEST(RotstoolPlayerRoster, BothCommandsFindTheNamesAndIdsInUse)
{
    using Type = LibEntry::Type;
    struct RosterCase {
        std::string description;
        std::vector<LibEntry> entries;
        std::string fixture; // The new character's ID, or part of the refusal.
        std::string restore; // RESTORED, or part of the refusal.
    };
    const std::string unused = "9000001";
    const std::string counted = "9000043";
    const std::string in_use = "is already in use by";
    const std::string no_links = "Symbolic links are refused.";
    const std::string unreadable = "The idnum in a legacy player file could not be read.";
    const std::string damaged = "failed to parse idnum";
    const std::string no_idnum = "a player file has contents but no idnum";
    const std::string too_large = "file is larger than 1 MiB";
    const std::string account = "accounts/K-O/other@example.com/";
    const std::string holds_id = player_text("Gimli", ID_IN_USE);
    const std::string no_id = "#player\nname        Gimli\nend\n";
    const std::string json = character_json("Gimli", 9000042);
    const std::string plain_link = "gimli.character.json";
    const std::vector<RosterCase> cases = {
        { "an account's character",
            { { account + "account.json", gimli_account(plain_link) },
                { account + plain_link, json } },
            counted, in_use },
        { "an account's character without a file",
            { { account + "account.json", gimli_account(plain_link) } },
            unused, RESTORED },
        { "an account's character in a subfolder",
            { { account + "account.json", gimli_account("old/" + plain_link) },
                { account + "old/" + plain_link, json } },
            counted, in_use },
        { "an account's character with a file in a subfolder and one the game uses",
            { { account + "account.json", gimli_account("old/" + plain_link) },
                { account + "old/" + plain_link, character_json("Gimli", 7) },
                { account + plain_link, json } },
            counted, in_use },
        { "an account's character with a path of another name",
            { { account + "account.json", gimli_account("wrong.character.json") },
                { account + plain_link, json } },
            counted, "unsafe character path" },
        { "an account's damaged character",
            { { account + "account.json", gimli_account(plain_link) },
                { account + plain_link, "{" } },
            "A linked character file is malformed", "failed to parse an account-native character" },
        { "an account's character that is a link",
            { { account + "account.json", gimli_account(plain_link) },
                { account + plain_link, "", Type::LINK } },
            no_links, "symlink encountered" },
        { "a huge character file of an account",
            { { account + "account.json", gimli_account(plain_link) },
                { account + plain_link, "", Type::HUGE_FILE } },
            too_large, too_large },
        { "an account in the folder of another email",
            { { "accounts/A-E/actual@example.com/account.json", gimli_account(plain_link) },
                { "accounts/A-E/actual@example.com/" + plain_link, json },
                { account + plain_link, json } },
            "is in the folder of another email", "does not match its directory path" },
        { "an old account record outside any folder",
            { { "accounts/K-O/other.json", gimli_account(plain_link) },
                { account + plain_link, json } },
            counted, in_use },
        { "an old account record without an email",
            { { "accounts/K-O/other.json", gimli_account(plain_link, "") } },
            "An account record has an invalid email.", RESTORED },
        { "a damaged account", { { account + "account.json", "{" } },
            "An account record is malformed", "failed to parse an account record" },
        { "a huge account record", { { account + "account.json", "", Type::HUGE_FILE } },
            too_large, too_large },
        { "accounts/ being a link", { { "accounts", "", Type::FOLDER_LINK } },
            no_links, "symlink encountered" },

        { "a deleted character's JSON copy", { { "players/ZZZ/gimli", json } }, counted, in_use },
        { "a deleted character's damaged JSON copy", { { "players/ZZZ/gimli", "{" } },
            unreadable, damaged },
        { "an unclaimed character", { { "unclaimed/F-J/gimli.character.json", json } }, counted,
            in_use },
        { "a damaged unclaimed character", { { "unclaimed/F-J/gimli.character.json", "{" } },
            "An unclaimed character file is malformed", damaged },
        { "an unclaimed character that is a link",
            { { "unclaimed/F-J/gimli.character.json", "", Type::LINK } }, no_links, "symlink encountered" },
        { "an unclaimed character's other files",
            { { "unclaimed/F-J/gimli.claim.json", "{" }, { "unclaimed/F-J/gimli.objects.json", "{" } },
            unused, RESTORED },

        { "an ID in a file name", { { "players/F-J/gimli.1.2.9000042.4.5", "" } }, counted, in_use },
        { "a damaged ID in a versioned file",
            { { "players/F-J/gimli.1.2.7.4.5", player_text("Gimli", "unknown") } }, unreadable,
            damaged },
        { "a versioned file without an ID inside", { { "players/F-J/gimli.1.2.7.4.5", no_id } },
            unused, RESTORED },
        { "a versioned file without any ID", { { "players/F-J/gimli.1.2.0.4.5", no_id } }, unreadable,
            no_idnum },
        { "a flat file without an ID", { { "players/F-J/gimli", no_id } },
            unreadable, no_idnum },
        { "an empty flat file", { { "players/F-J/gimli", "" } }, unused, RESTORED },
        { "a flat file of blank lines", { { "players/F-J/gimli", " \t\r\n\n" } },
            unreadable, no_idnum },
        { "a flat file that is a link", { { "players/F-J/gimli", "", Type::LINK } },
            no_links, "symlink encountered" },
        { "a versioned file that is a link",
            { { "players/F-J/gimli.1.2.7.4.5", "", Type::LINK } }, no_links, "symlink encountered" },
        { "a backup that is a link", { { "players/F-J/gimli.bak", "", Type::LINK } }, no_links,
            "symlink encountered" },
        { "players/ being a link", { { "players", "", Type::FOLDER_LINK } }, no_links,
            "symlink encountered" },
        { "a folder of players/ being a link", { { "players/F-J", "", Type::FOLDER_LINK } },
            no_links, "symlink encountered" },
        { "a huge flat file", { { "players/F-J/gimli", "", Type::HUGE_FILE } },
            too_large, too_large },
        { "a huge versioned file", { { "players/F-J/gimli.1.2.7.4.5", "", Type::HUGE_FILE } },
            too_large, too_large },

        { "a backup with an ID", { { "players/F-J/gimli.bak", holds_id } }, counted, in_use },
        { "a backup without an ID", { { "players/F-J/gimli.bak", "notes" } }, unreadable, no_idnum },
        { "an empty backup", { { "players/F-J/gimli.bak", "" } }, unused, RESTORED },
        { "a file name with letters for numbers",
            { { "players/F-J/gimli.x.y.9000042.z.w", player_text("Gimli", "7") } }, counted,
            RESTORED },
        { "an ID inside a file name with letters for numbers",
            { { "players/F-J/gimli.x.y.7.z.w", holds_id } }, counted, RESTORED },
        { "a damaged ID in a file name with letters for numbers",
            { { "players/F-J/gimli.x.y.7.z.w", player_text("Gimli", "unknown") } }, unused,
            RESTORED },
        { "an ID in a file name with a gap", { { "players/F-J/gimli..2.9000042.4.5", "" } },
            counted, RESTORED },
        { "a damaged ID in a file name with a gap",
            { { "players/F-J/gimli..2.7.4.5", player_text("Gimli", "unknown") } }, unused,
            RESTORED },
        { "no ID in a file name with a letter for its ID",
            { { "players/F-J/gimli.1.2.x.4.5", no_id } }, unused, RESTORED },
        { "two idnum lines, the first in use",
            { { "players/F-J/gimli", "idnum       9000042\nidnum       7\nend\n" } }, counted,
            in_use },
        { "two idnum lines, the last in use",
            { { "players/F-J/gimli", "idnum       7\nidnum       9000042\nend\n" } }, unused,
            RESTORED },
        { "a folder named like a player file",
            { { "players/F-J/gimli.1.2.9000042.4.5", "", Type::FOLDER } }, counted, RESTORED },
        { "a CVS file, which the game's index skips",
            { { "players/F-J/CVSgimli.1.2.9000042.4.5", "" } }, unused, RESTORED },
        { "a hidden file", { { "players/F-J/.gimli.1.2.9000042.4.5", "" } }, unused, RESTORED },

        { "a damaged file of the restored character",
            { { "players/A-E/aragorn.bak", player_text("Aragorn", "unknown") } }, unreadable, RESTORED },
        { "an unclaimed copy of the restored character",
            { { "unclaimed/A-E/aragorn.character.json", character_json("Aragorn", 9000042) } },
            counted, RESTORED },
        { "a deleted copy of the restored character",
            { { "players/ZZZ/aragorn", character_json("Aragorn", 9000042) } }, counted, RESTORED },
    };
    for (const RosterCase& roster_case : cases) {
        SCOPED_TRACE(roster_case.description);
        const ScratchLib fixture_lib;
        const bool built = build_lib(fixture_lib, roster_case.entries);
        if (!built) {
            continue; // This host does not allow links.
        }

        const std::string fixture = fixture_idnum(fixture_lib, "writer@example.com", "Zed");
        EXPECT_NE(fixture.find(roster_case.fixture), std::string::npos) << fixture;

        const ScratchLib restore_lib;
        build_lib(restore_lib, roster_case.entries);
        std::string restore = restore_aragorn(restore_lib, ID_IN_USE);
        if (restore.empty()) {
            restore = RESTORED;
        }
        EXPECT_NE(restore.find(roster_case.restore), std::string::npos) << restore;
        EXPECT_EQ(restore.find("other@example.com"), std::string::npos) << restore;
    }
}

TEST(RotstoolPlayerRoster, RestoreRefusesALinkOfItsOwnCharacterInPlayers)
{
    const ScratchLib scratch;
    if (!build_lib(scratch, { { "players/ZZZ/aragorn", "", LibEntry::Type::LINK } })) {
        GTEST_SKIP() << "This host does not allow links.";
    }
    const std::string refusal = restore_aragorn(scratch, "99");
    EXPECT_NE(refusal.find("symlink encountered"), std::string::npos) << refusal;
}

TEST(RotstoolPlayerRoster, RestoreWithoutAnArchivedIdChecksOnlyAccountRecords)
{
    const ScratchLib scratch;
    scratch.write("legacy_archive/A-E/aragorn/1700000000-0/players/aragorn", "notes");
    scratch.write("players/F-J/gimli", "notes");
    scratch.write("accounts/K-O/other@example.com/account.json", "{");
    const std::vector<std::string> restore { "legacy", "restore", "--lib", scratch.root.string(),
        "aragorn" };
    const RunResult refused = run_command(restore);
    EXPECT_NE(refused.err.find("failed to parse an account record"), std::string::npos)
        << refused.err;

    scratch.write("accounts/K-O/other@example.com/account.json",
        gimli_account("gimli.character.json"));
    const RunResult restored = run_command(restore);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.err;
}

TEST(RotstoolPlayerRoster, BothCommandsWarnOfAListedCharacterWithoutAFile)
{
    const ScratchLib scratch;
    scratch.write("accounts/K-O/other@example.com/account.json",
        gimli_account("gimli.character.json"));
    const RunResult written = write_fixture(scratch, "writer@example.com", "Zed");
    EXPECT_EQ(written.status, rotstool::EXIT_CODE_SUCCESS) << written.err;
    EXPECT_NE(written.err.find("rotstool fixtures write: warning: account #1 character #1 (gimli)"),
        std::string::npos)
        << written.err;
    EXPECT_EQ(written.err.find("other@example.com"), std::string::npos) << written.err;

    const RunResult taken = write_fixture(scratch, "second@example.com", "Gimli");
    EXPECT_NE(taken.err.find("already exists in the lib"), std::string::npos) << taken.err;

    const RunResult restored = run_restore(scratch, ID_IN_USE);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.err;
    EXPECT_NE(restored.err.find("warning: an account lists character 'gimli'"), std::string::npos)
        << restored.err;
    EXPECT_EQ(restored.err.find("other@example.com"), std::string::npos) << restored.err;
}

TEST(RotstoolPlayerRoster, BothCommandsNameTheLegacyFileThatStopsThem)
{
    const ScratchLib scratch;
    scratch.write("players/F-J/gimli.1.2.7.4.5", "");
    const fs::path file = scratch.root / "players/F-J/gimli.1.2.7.4.5";
    std::error_code error;
    fs::permissions(file, fs::perms::none, error);
    ASSERT_FALSE(error) << error.message();
    if (std::ifstream(file).is_open()) {
        GTEST_SKIP() << "This user can read every file.";
    }

    const RunResult written = write_fixture(scratch, "writer@example.com", "Zed");
    EXPECT_NE(written.err.find("(players/F-J/gimli.1.2.7.4.5): This file or directory could not be"),
        std::string::npos)
        << written.err;
    const RunResult restored = run_restore(scratch, ID_IN_USE);
    EXPECT_NE(restored.err.find("could not read a file"), std::string::npos) << restored.err;
    EXPECT_NE(restored.err.find("players/F-J/gimli.1.2.7.4.5"), std::string::npos) << restored.err;
}
