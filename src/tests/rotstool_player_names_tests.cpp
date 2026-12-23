/* rotstool_player_names_tests.cpp: which names rotstool's commands find in a lib. */

#include "rotstool_command.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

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

// Restores the archived character aragorn, whose file name and text hold idnum, into scratch.
// Returns what the command wrote to standard error, or nothing when it succeeded.
std::string restore_aragorn(const ScratchLib& scratch, const std::string& idnum)
{
    scratch.write("legacy_archive/A-E/aragorn/1700000000-1/players/aragorn.20.1." + idnum
            + ".1700000000.0",
        player_text("Aragorn", idnum));
    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", scratch.root.string(), "aragorn" }, out, err);
    if (status == rotstool::EXIT_CODE_SUCCESS) {
        return { };
    }
    return "refused: " + err.str();
}

// Runs rotstool fixtures write for one character of the account at email. Returns the
// character's new ID as text, or the refusal.
std::string fixture_idnum(
    const ScratchLib& scratch, const std::string& email, const std::string& name)
{
    std::ofstream spec("spec.json", std::ios::binary | std::ios::trunc);
    spec << R"({ "account": { "email": ")" << email << R"(", "password": "Writer1pass" },)"
         << R"( "characters": [ { "name": ")" << name << R"(", "race": "human", "sex": "male",)"
         << R"( "class": "warrior", "level": 5, "load_room": 1101 } ] })";
    spec.close();
    EXPECT_TRUE(spec.good());

    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(
        { "fixtures", "write", "--lib", scratch.root.string(), "--random-seed", "1", "spec.json" }, out, err);
    if (status != rotstool::EXIT_CODE_SUCCESS) {
        return "refused: " + err.str();
    }

    const std::string line = out.str();
    const std::size_t name_end = line.find('\t');
    const std::size_t idnum_end = line.find('\t', name_end + 1);
    return line.substr(name_end + 1, idnum_end - name_end - 1);
}

} // namespace

TEST(RotstoolPlayerNames, RestoreChecksIdsOnlyInFlatAndFullyNumberedNames)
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
        // Names that are neither form are not read at all.
        { "gimli..2.99.4.5", "99", false },
        { "gimli.1.2.99.4.", "99", false },
        { "gimli.x.y.99.z.w", "99", false },
        { "gimli.1.2.99.4", "99", false },
        { "gimli.1.2.99.4.5.6", "99", false },
        { "gimli.bak", "99", false },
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
