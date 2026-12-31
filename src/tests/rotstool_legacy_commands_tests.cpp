#include "rotstool_command.h"

#include "rots/legacy_archive/legacy_character_archive.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/character_record.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Creates and removes an isolated temporary directory for one test case.
class ScopedTempDir {
public:
    ScopedTempDir()
    {
        static std::atomic<unsigned long long> counter { 0 };
        const std::chrono::steady_clock::rep tick = std::chrono::steady_clock::now().time_since_epoch().count();
        const unsigned long long sequence = counter.fetch_add(1);
        std::error_code temp_error;
        const fs::path base = fs::temp_directory_path(temp_error);
        EXPECT_FALSE(temp_error) << temp_error.message();
        const std::string tick_text = std::to_string(tick);
        const std::string sequence_text = std::to_string(sequence);
        path_ = base / ("rots-rotstool-legacy-test-" + tick_text + "-" + sequence_text);
        std::error_code create_error;
        fs::create_directories(path_, create_error);
        EXPECT_FALSE(create_error) << create_error.message();
    }

    ~ScopedTempDir()
    {
        std::error_code remove_error;
        fs::remove_all(path_, remove_error);
        EXPECT_FALSE(remove_error) << remove_error.message();
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;

    // Returns the owned temporary directory path.
    const fs::path& path() const noexcept { return path_; }

private:
    // Owned scratch directory removed on destruction.
    fs::path path_;
};

// Returns true when path exists according to non-following symlink_status.
bool path_exists(const fs::path& path)
{
    std::error_code error;
    const fs::file_status status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory) {
        return false;
    }

    EXPECT_FALSE(error) << "Failed to inspect " << path << ": " << error.message();
    return status.type() != fs::file_type::not_found;
}

// Writes content to path, creating parent directories as needed.
void write_file(const fs::path& path, std::string_view content)
{
    std::error_code error;
    const fs::path parent = path.parent_path();
    fs::create_directories(parent, error);
    ASSERT_FALSE(error) << error.message();
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(output.is_open()) << "Failed to open " << path;
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.close();
    ASSERT_TRUE(output.good()) << "Failed to write " << path;
}

// Reads the full byte contents of path.
std::string read_file(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input.is_open()) << "Failed to open " << path;
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

// Builds a minimal account JSON document with one optional character link.
std::string make_account_json(std::string_view account_name, std::string_view email,
    std::string_view character_name, std::string_view object_path = "",
    std::string_view last_played = "", std::string_view extra_field = "")
{
    std::ostringstream output;
    output << "{\n"
           << "  \"version\": 1,\n"
           << "  \"account_name\": \"" << account_name << "\",\n"
           << "  \"normalized_email\": \"" << email << "\",\n";
    if (!character_name.empty()) {
        std::string resolved_object;
        if (object_path.empty()) {
            resolved_object = std::string(character_name) + ".objects.json";
        } else {
            resolved_object = std::string(object_path);
        }

        output << "  \"characters\": [\"" << character_name << "\"],\n"
               << "  \"character_links\": [{\"character_name\": \"" << character_name
               << "\", \"character_path\": \"" << character_name << ".character.json"
               << "\", \"object_path\": \"" << resolved_object
               << "\", \"exploits_path\": \"" << character_name << ".exploits.json\"}],\n";
    } else {
        output << "  \"characters\": [],\n"
               << "  \"character_links\": [],\n";
    }

    if (!last_played.empty()) {
        output << "  \"last_played_character\": \"" << last_played << "\",\n";
    }

    if (!extra_field.empty()) {
        output << "  \"custom_meta\": \"" << extra_field << "\",\n";
    }

    output << "  \"updated_at\": 1700000000\n"
           << "}\n";
    return output.str();
}

// Encodes a valid schema-1 character JSON document using persistence_codec.
std::string make_character_json(std::string_view name, std::uint64_t persistent_id)
{
    rots::persistence_dto::CharacterRecord record;
    record.name = std::string(name);
    record.persistent_id = rots::domain_ids::PersistentId { persistent_id };
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(record);
    EXPECT_TRUE(encoded);
    if (!encoded) {
        return {};
    }

    return *encoded.value();
}

// Formats a minimal legacy text player file with an optional multiline description.
std::string make_legacy_player_text(
    std::string_view name, long idnum, std::string_view description = "")
{
    std::ostringstream output;
    output << "#player\n"
           << "name        " << name << "\n";
    if (!description.empty()) {
        if (description.back() == '~' && description.find('\n') != std::string_view::npos
            && description.rfind("TRIMMED:", 0) == 0) {
            const std::string_view trimmed = description.substr(8);
            output << "description\n"
                   << trimmed << "\n";
        } else {
            output << "description " << description << "\n";
        }
    }

    output << "idnum       " << idnum << "\n"
           << "end\n";
    return output.str();
}

// Exit code and both streams of one run.
struct RestoreRun {
    int status = 0; // Process exit code.
    std::string output; // Standard output.
    std::string errors; // Standard error.
};

// Runs rotstool legacy restore for Pippin on lib.
RestoreRun restore_pippin(const fs::path& lib, bool unlink)
{
    std::vector<std::string> arguments { "legacy", "restore", "--lib", lib.string(), "pippin" };
    if (unlink) {
        arguments.insert(arguments.end() - 1, "--unlink");
    }
    std::ostringstream out;
    std::ostringstream err;
    RestoreRun run;
    run.status = rotstool::run_rotstool(arguments, out, err);
    run.output = out.str();
    run.errors = err.str();
    return run;
}

// Returns every file below root with its contents, by relative path.
std::map<std::string, std::string> read_tree(const fs::path& root)
{
    std::map<std::string, std::string> files;
    std::error_code error;
    fs::recursive_directory_iterator entry(root, error);
    for (; !error && entry != fs::recursive_directory_iterator(); entry.increment(error)) {
        if (entry->is_regular_file(error)) {
            files[entry->path().lexically_relative(root).generic_string()] = read_file(entry->path());
        }
    }
    EXPECT_FALSE(error) << error.message();
    return files;
}

TEST(RotstoolLegacyCommands, ListAndRestoreWithUnlinkBackUpAndPreserveSiblingCharacter)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "aragorn");
    const std::string aragorn_legacy = make_legacy_player_text("Aragorn", 42);
    write_file(char_archive / "1700000000-42/players/aragorn.20.1.42.1700000000.0", aragorn_legacy);
    write_file(char_archive / "1700000000-42/plrobjs/aragorn.obj", "obj-bytes");
    write_file(char_archive / "1700000000-42/exploits/aragorn.exploits", "exploit-bytes");

    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const fs::path account_file = account_dir / "account.json";
    const std::string account_json = R"({
  "version": 1,
  "account_name": "alpha",
  "normalized_email": "player@example.com",
  "characters": ["aragorn", "boromir"],
  "character_links": [
    {"character_name": "aragorn", "character_path": "aragorn.character.json", "object_path": "aragorn.objects.json", "exploits_path": "aragorn.exploits.json"},
    {"character_name": "boromir", "character_path": "boromir.character.json", "object_path": "boromir.objects.json", "exploits_path": "boromir.exploits.json"}
  ],
  "last_played_character": "aragorn",
  "custom_meta": "keep-me",
  "updated_at": 1700000000
}
)";
    const std::string aragorn_json = make_character_json("Aragorn", 42);
    const std::string boromir_json = make_character_json("Boromir", 43);
    write_file(account_file, account_json);
    write_file(account_dir / "aragorn.character.json", aragorn_json);
    write_file(account_dir / "aragorn.objects.json", "{\"objs\":42}");
    write_file(account_dir / "aragorn.exploits.json", "{\"exploits\":42}");
    write_file(account_dir / "boromir.character.json", boromir_json);

    std::ostringstream list_out;
    std::ostringstream list_err;
    const int list_status = rotstool::run_rotstool(
        { "legacy", "list", "--lib", lib_text, "--", "aragorn" }, list_out, list_err);
    EXPECT_EQ(list_status, rotstool::EXIT_CODE_SUCCESS);
    EXPECT_TRUE(list_err.str().empty()) << list_err.str();
    EXPECT_EQ(list_out.str(),
        "1700000000-42\texploits/aragorn.exploits\t"
        "players/aragorn.20.1.42.1700000000.0\tplrobjs/aragorn.obj\n");

    // Without --unlink, active account links are refused without leaking email or touching disk.
    std::ostringstream refuse_out;
    std::ostringstream refuse_err;
    const int refuse_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "aragorn" }, refuse_out, refuse_err);
    EXPECT_EQ(refuse_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(refuse_err.str().find("--unlink"), std::string::npos) << refuse_err.str();
    EXPECT_EQ(refuse_err.str().find("player@example.com"), std::string::npos) << refuse_err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/aragorn.20.1.42.1700000000.0"));

    // With --unlink, originals are restored, account JSON is backed up, and boromir stays intact.
    std::ostringstream restore_out;
    std::ostringstream restore_err;
    const int restore_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "aragorn" },
        restore_out, restore_err);
    EXPECT_EQ(restore_status, rotstool::EXIT_CODE_SUCCESS) << restore_err.str();
    const std::string restore_line = restore_out.str();
    const std::string backup_marker = "\tbackup=";
    const std::size_t backup_pos = restore_line.find(backup_marker);
    ASSERT_NE(backup_pos, std::string::npos) << restore_line;
    std::string backup_id = restore_line.substr(backup_pos + backup_marker.size());
    if (!backup_id.empty() && backup_id.back() == '\n') {
        backup_id.pop_back();
    }

    EXPECT_NE(restore_line.find("\tunlinked\t3 file(s)\tbackup=replaced-account-"),
        std::string::npos)
        << restore_line;
    EXPECT_EQ(read_file(lib / "players/A-E/aragorn.20.1.42.1700000000.0"), aragorn_legacy);
    EXPECT_EQ(read_file(lib / "plrobjs/A-E/aragorn.obj"), "obj-bytes");
    EXPECT_EQ(read_file(lib / "exploits/A-E/aragorn.exploits"), "exploit-bytes");
    EXPECT_FALSE(path_exists(account_dir / "aragorn.character.json"));
    EXPECT_FALSE(path_exists(account_dir / "aragorn.objects.json"));
    EXPECT_FALSE(path_exists(account_dir / "aragorn.exploits.json"));
    EXPECT_EQ(read_file(account_dir / "boromir.character.json"), boromir_json);
    EXPECT_EQ(read_file(char_archive / "1700000000-42/players/aragorn.20.1.42.1700000000.0"),
        aragorn_legacy);

    // Backed-up JSON files hold the original bytes and stay hidden from legacy list.
    const fs::path backup_dir = char_archive / backup_id;
    EXPECT_EQ(read_file(backup_dir / "aragorn.character.json"), aragorn_json);
    EXPECT_EQ(read_file(backup_dir / "aragorn.objects.json"), "{\"objs\":42}");
    EXPECT_EQ(read_file(backup_dir / "aragorn.exploits.json"), "{\"exploits\":42}");
    std::ostringstream relist_out;
    std::ostringstream relist_err;
    EXPECT_EQ(rotstool::run_rotstool(
                  { "legacy", "list", "--lib", lib_text, "aragorn" }, relist_out, relist_err),
        rotstool::EXIT_CODE_SUCCESS);
    EXPECT_EQ(relist_out.str().find("replaced-account-"), std::string::npos);

    const std::string updated_account_json = read_file(account_file);
    EXPECT_NE(updated_account_json.find("\"custom_meta\": \"keep-me\""), std::string::npos)
        << updated_account_json;
    const rots::persistence_codec::Result<rots::persistence_dto::AccountRecord> decoded = rots::persistence_codec::decode_account(updated_account_json);
    ASSERT_TRUE(decoded);
    const rots::persistence_dto::AccountRecord& record = *decoded.value();
    ASSERT_EQ(record.characters.size(), 1u);
    EXPECT_EQ(record.characters[0], "boromir");
    ASSERT_EQ(record.character_links.size(), 1u);
    EXPECT_EQ(record.character_links[0].character_name, "boromir");
    EXPECT_TRUE(record.last_played_character.empty());
}

TEST(RotstoolLegacyCommands, RestoreRefusesAccountIdnumCollisionWithoutEmailLeak)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "aragorn");
    const std::string aragorn_legacy = make_legacy_player_text("Aragorn", 99);
    write_file(char_archive / "1700000000-99/players/aragorn.20.1.99.1700000000.0", aragorn_legacy);

    const fs::path other_account_dir = lib / "accounts/K-O/other@example.com";
    const std::string other_account_json = make_account_json("beta", "other@example.com", "legolas");
    const std::string legolas_json = make_character_json("Legolas", 99);
    write_file(other_account_dir / "account.json", other_account_json);
    write_file(other_account_dir / "legolas.character.json", legolas_json);

    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "aragorn" }, out, err);
    EXPECT_EQ(status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("account-native character 'legolas'"), std::string::npos) << err.str();
    EXPECT_EQ(err.str().find("other@example.com"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/aragorn.20.1.99.1700000000.0"));
}

TEST(RotstoolLegacyCommands, RestoreRefusesLegacyZzzAndMalformedAccountAndMultilineIdnum)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "aragorn");
    const std::string aragorn_legacy = make_legacy_player_text("Aragorn", 99);
    write_file(char_archive / "1700000000-99/players/aragorn.20.1.99.1700000000.0", aragorn_legacy);

    // Embedded padded "idnum       1" and lowercase "end" inside a trimmed 11-char description
    // must not hide the real idnum 99.
    const std::string gimli_legacy = make_legacy_player_text(
        "Gimli", 99, "TRIMMED:Line one\nidnum       1\nend\nClosing~");
    write_file(lib / "players/ZZZ/gimli.20.1.99.1700000000.0", gimli_legacy);
    std::ostringstream out;
    std::ostringstream err;
    const int zzz_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "aragorn" }, out, err);
    EXPECT_EQ(zzz_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("live legacy character 'gimli'"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/aragorn.20.1.99.1700000000.0"));

    // Inline padded "description Line one..." must also keep skipping until '~'.
    const std::string gimli_padded = make_legacy_player_text(
        "Gimli", 99, "Line one\nidnum       1\nend\nClosing~");
    write_file(lib / "players/ZZZ/gimli.20.1.99.1700000000.0", gimli_padded);
    out.str("");
    err.str("");
    const int padded_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "aragorn" }, out, err);
    EXPECT_EQ(padded_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("live legacy character 'gimli'"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/aragorn.20.1.99.1700000000.0"));

    // Remove gimli cleanly and test malformed account file.
    std::error_code remove_error;
    fs::remove(lib / "players/ZZZ/gimli.20.1.99.1700000000.0", remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();
    write_file(lib / "accounts/K-O/other@example.com/account.json", "{not valid json");
    out.str("");
    err.str("");
    const int malformed_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "aragorn" }, out, err);
    EXPECT_EQ(malformed_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("failed to parse an account record"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/aragorn.20.1.99.1700000000.0"));
}

TEST(RotstoolLegacyCommands, RestoreRefusesEmailDirectoryMismatchAndEmptyEmailFlatUnlink)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "frodo");
    const std::string frodo_legacy = make_legacy_player_text("Frodo", 10);
    write_file(char_archive / "1000-10/players/frodo.20.1.10.1000.0", frodo_legacy);

    // Mismatched directory email vs account.json normalized_email must fail closed.
    const std::string mismatched_json = make_account_json("alpha", "other@example.com", "frodo");
    write_file(lib / "accounts/A-E/actual@example.com/account.json", mismatched_json);
    std::ostringstream out;
    std::ostringstream err;
    const int mismatch_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "frodo" }, out, err);
    EXPECT_EQ(mismatch_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("does not match its directory path"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/F-J/frodo.20.1.10.1000.0"));

    // Replace with flat account lacking normalized_email: must not treat bucket root as asset_dir.
    std::error_code remove_error;
    fs::remove(lib / "accounts/A-E/actual@example.com/account.json", remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();
    const std::string flat_json = make_account_json("alpha", "", "frodo");
    write_file(lib / "accounts/A-E/alpha.json", flat_json);
    out.str("");
    err.str("");
    const int flat_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "frodo" }, out, err);
    EXPECT_EQ(flat_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("no resolvable asset directory"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/F-J/frodo.20.1.10.1000.0"));
}

TEST(RotstoolLegacyCommands, RestoreRollsBackOnPreCommitSymlinkTempFailure)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "pippin");
    const std::string pippin_legacy = make_legacy_player_text("Pippin", 55);
    write_file(char_archive / "1000-55/players/pippin.20.1.55.1000.0", pippin_legacy);

    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const std::string account_json = make_account_json("alpha", "player@example.com", "pippin");
    const std::string pippin_json = make_character_json("Pippin", 55);
    write_file(account_dir / "account.json", account_json);
    write_file(account_dir / "pippin.character.json", pippin_json);

    // Place a symlink at account.json.tmp so write_file_atomic fails pre-commit.
    const fs::path decoy = lib / "decoy.json";
    write_file(decoy, "decoy");
    std::error_code sym_error;
    fs::create_symlink(decoy, account_dir / "account.json.tmp", sym_error);
    if (sym_error) {
        GTEST_SKIP() << "Host filesystem denied symlink creation: " << sym_error.message();
    }

    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "pippin" }, out, err);
    EXPECT_EQ(status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("restored files removed"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/P-T/pippin.20.1.55.1000.0"));
    EXPECT_EQ(read_file(account_dir / "pippin.character.json"), pippin_json);
    EXPECT_EQ(read_file(account_dir / "account.json"), account_json);
    EXPECT_EQ(read_file(decoy), "decoy");
}

// A linked character's saves leave live plrobjs/ and exploits/ files behind.
TEST(RotstoolLegacyCommands, RestoreUnlinkReplacesFilesLeftBySavesAndPutsThemBackOnFailure)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "pippin");
    const std::string pippin_legacy = make_legacy_player_text("Pippin", 55);
    write_file(char_archive / "1000-55/players/pippin.20.1.55.1000.0", pippin_legacy);
    write_file(char_archive / "1000-55/plrobjs/pippin.obj", "archived-objects");

    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const std::string account_json = make_account_json("alpha", "player@example.com", "pippin");
    const std::string pippin_json = make_character_json("Pippin", 55);
    write_file(account_dir / "account.json", account_json);
    write_file(account_dir / "pippin.character.json", pippin_json);
    const fs::path live_objects = lib / "plrobjs/P-T/pippin.obj";
    const fs::path live_exploits = lib / "exploits/P-T/pippin.exploits";
    write_file(live_objects, "played-objects");
    write_file(live_exploits, "played-exploits");

    // A folder in the way of account.json.tmp fails the unlink before account.json is replaced.
    const fs::path temp_blocker = account_dir / "account.json.tmp";
    write_file(temp_blocker / "blocker", "x");
    std::ostringstream failed_out;
    std::ostringstream failed_err;
    const int failed_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "pippin" }, failed_out, failed_err);
    EXPECT_EQ(failed_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(failed_err.str().find("account backup retained as"), std::string::npos)
        << failed_err.str();
    EXPECT_EQ(read_file(live_objects), "played-objects");
    EXPECT_EQ(read_file(live_exploits), "played-exploits");
    EXPECT_EQ(read_file(account_dir / "pippin.character.json"), pippin_json);
    EXPECT_FALSE(path_exists(lib / "players/P-T/pippin.20.1.55.1000.0"));
    std::error_code remove_error;
    fs::remove_all(temp_blocker, remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();

    std::ostringstream out;
    std::ostringstream err;
    const int status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "pippin" }, out, err);
    ASSERT_EQ(status, rotstool::EXIT_CODE_SUCCESS) << err.str();
    EXPECT_EQ(read_file(lib / "players/P-T/pippin.20.1.55.1000.0"), pippin_legacy);
    EXPECT_EQ(read_file(live_objects), "archived-objects");
    EXPECT_FALSE(path_exists(live_exploits));
    EXPECT_FALSE(path_exists(lib / "plrobjs/P-T/pippin.obj.replaced-pending"));
    EXPECT_FALSE(path_exists(lib / "exploits/P-T/pippin.exploits.replaced-pending"));

    const std::string restore_line = out.str();
    const std::string backup_marker = "\tbackup=";
    const std::size_t backup_pos = restore_line.find(backup_marker);
    ASSERT_NE(backup_pos, std::string::npos) << restore_line;
    std::string backup_id = restore_line.substr(backup_pos + backup_marker.size());
    backup_id.pop_back();
    EXPECT_EQ(read_file(char_archive / backup_id / "pippin.obj"), "played-objects");
    EXPECT_EQ(read_file(char_archive / backup_id / "pippin.exploits"), "played-exploits");
    EXPECT_EQ(read_file(char_archive / backup_id / "pippin.character.json"), pippin_json);
}

TEST(RotstoolLegacyCommands, RestoreRefusesUnsafeObjectPathAndMultipleBundlesWithoutFlag)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "frodo");
    const std::string frodo_legacy = make_legacy_player_text("Frodo", 10);
    write_file(char_archive / "1000-10/players/frodo.20.1.10.1000.0", frodo_legacy);
    write_file(char_archive / "2000-10/players/frodo.20.1.10.2000.0", frodo_legacy);

    std::ostringstream out;
    std::ostringstream err;
    const int multi_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "frodo" }, out, err);
    EXPECT_EQ(multi_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("--bundle"), std::string::npos) << err.str();

    // Unlinked character with explicit --bundle restores cleanly with status "none".
    out.str("");
    err.str("");
    const int kept_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--bundle=1000-10", "frodo" }, out, err);
    EXPECT_EQ(kept_status, rotstool::EXIT_CODE_SUCCESS) << err.str();
    EXPECT_EQ(out.str(), "frodo\t1000-10\tnone\t1 file(s)\n");

    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const std::string bad_account_json = make_account_json(
        "gamma", "player@example.com", "frodo", "../escape/frodo.objects.json");
    write_file(account_dir / "account.json", bad_account_json);
    out.str("");
    err.str("");
    const int unsafe_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--bundle", "2000-10", "--unlink", "frodo" },
        out, err);
    EXPECT_EQ(unsafe_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("safe canonical paths"), std::string::npos) << err.str();
}

TEST(RotstoolLegacyCommands, ListValidatesUsageAndReturnsEmptyForNoBundles)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    std::ostringstream out;
    std::ostringstream err;
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "aragorn" }, out, err),
        rotstool::EXIT_CODE_USAGE);
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib=", "aragorn" }, out, err),
        rotstool::EXIT_CODE_USAGE);
    out.str("");
    err.str("");
    EXPECT_EQ(rotstool::run_rotstool({ "legacy", "list", "--lib=" + lib_text, "aragorn" }, out, err),
        rotstool::EXIT_CODE_SUCCESS);
    EXPECT_TRUE(out.str().empty());
    EXPECT_TRUE(err.str().empty());
}

TEST(RotstoolLegacyCommands, RestoreUnlinkRefusesMismatchedIdnumAndUnownedCharacter)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "arwen");
    const std::string arwen_legacy = make_legacy_player_text("Arwen", 42);
    write_file(char_archive / "1000-42/players/arwen.20.1.42.1000.0", arwen_legacy);

    // 1. --unlink with no owning account must fail cleanly without writing live legacy files.
    std::ostringstream out;
    std::ostringstream err;
    const int unowned_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "arwen" }, out, err);
    EXPECT_EQ(unowned_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("not linked to any account"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/arwen.20.1.42.1000.0"));

    // 2. --unlink with a different character sharing the same name (idnum 900 vs archive 42)
    // must refuse without deleting the new player's character or creating a backup.
    const fs::path other_account_dir = lib / "accounts/P-T/other@example.com";
    const std::string other_account_json = make_account_json("beta", "other@example.com", "arwen");
    const std::string new_arwen_json = make_character_json("Arwen", 900);
    write_file(other_account_dir / "account.json", other_account_json);
    write_file(other_account_dir / "arwen.character.json", new_arwen_json);

    out.str("");
    err.str("");
    const int mismatch_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "arwen" }, out, err);
    EXPECT_EQ(mismatch_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(err.str().find("does not match"), std::string::npos) << err.str();
    EXPECT_EQ(err.str().find("other@example.com"), std::string::npos) << err.str();
    EXPECT_FALSE(path_exists(lib / "players/A-E/arwen.20.1.42.1000.0"));
    EXPECT_EQ(read_file(other_account_dir / "arwen.character.json"), new_arwen_json);
    std::error_code backup_iter_error;
    const fs::directory_iterator backup_end;
    fs::directory_iterator backup_it(char_archive, backup_iter_error);
    while (!backup_iter_error && backup_it != backup_end) {
        const fs::path entry_path = backup_it->path();
        const fs::path entry_filename = entry_path.filename();
        const std::string entry_name = entry_filename.string();
        EXPECT_NE(entry_name.rfind("replaced-account-", 0), 0u) << entry_name;
        backup_it.increment(backup_iter_error);
    }
    ASSERT_FALSE(backup_iter_error) << backup_iter_error.message();
}

TEST(RotstoolLegacyCommands, RestoreUnlinkTightensReplacedTempAndSanitizesEarlyErrors)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string lib_text = lib.string();

    // Early --lib error must sanitize ASCII C0 and C1 control bytes before emitting to stderr.
    std::ostringstream out;
    std::ostringstream err;
    const std::string bad_lib = lib_text + "/missing\x1b\r\x9b" "dir";
    const int bad_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", bad_lib, "arwen" }, out, err);
    EXPECT_EQ(bad_status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_EQ(err.str().find('\x1b'), std::string::npos) << err.str();
    EXPECT_EQ(err.str().find('\r'), std::string::npos) << err.str();
    EXPECT_EQ(err.str().find('\x9b'), std::string::npos) << err.str();
    EXPECT_NE(err.str().find("missing???dir"), std::string::npos) << err.str();

    // Pre-existing loose-mode account.json.tmp must not leak permissions onto the replaced file.
    const fs::path char_archive = legacy_archive::character_archive_directory(lib, "sam");
    const std::string sam_legacy = make_legacy_player_text("Sam", 77);
    write_file(char_archive / "1000-77/players/sam.20.1.77.1000.0", sam_legacy);
    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const fs::path account_file = account_dir / "account.json";
    const std::string account_json = make_account_json("alpha", "player@example.com", "sam");
    const std::string sam_json = make_character_json("Sam", 77);
    write_file(account_file, account_json);
    write_file(account_dir / "sam.character.json", sam_json);
    const fs::path stale_tmp = account_dir / "account.json.tmp";
    write_file(stale_tmp, "stale");
    std::error_code perm_error;
    fs::permissions(stale_tmp,
        fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::others_read,
        fs::perm_options::replace, perm_error);
    ASSERT_FALSE(perm_error) << perm_error.message();

    out.str("");
    err.str("");
    const int restore_status = rotstool::run_rotstool(
        { "legacy", "restore", "--lib", lib_text, "--unlink", "sam" }, out, err);
    EXPECT_EQ(restore_status, rotstool::EXIT_CODE_SUCCESS) << err.str();
    const fs::file_status final_status = fs::symlink_status(account_file, perm_error);
    ASSERT_FALSE(perm_error) << perm_error.message();
    const fs::perms group_other = fs::perms::group_all | fs::perms::others_all;
    EXPECT_EQ(final_status.permissions() & group_other, fs::perms::none);
    EXPECT_FALSE(path_exists(account_dir / "sam.character.json"));
    const std::string updated_account_json = read_file(account_file);
    EXPECT_EQ(updated_account_json.find("\"sam\""), std::string::npos) << updated_account_json;
}

// The files of a lib where Pippin was converted, played on and is to be restored, and the same files
// at each point where a restore can be interrupted.
class InterruptedRestore : public testing::Test {
protected:
    void SetUp() override
    {
        write_file(lib / ARCHIVE / "1000-55/players/pippin.20.1.55.1000.0", ARCHIVED_PLAYER);
        write_file(lib / ARCHIVE / "1000-55/plrobjs/pippin.obj", "archived-objects");
        write_file(lib / ACCOUNT / "account.json", make_account_json("alpha", "player@example.com", "pippin"));
        for (const std::string& file : ACCOUNT_FILES) {
            write_file(lib / ACCOUNT / file, account_contents(file));
        }
        write_file(lib / "plrobjs/P-T/pippin.obj", "played-objects");
        write_file(lib / "exploits/P-T/pippin.exploits", "played-exploits");
    }

    // Returns what one of the character's account files holds.
    static std::string account_contents(const std::string& file)
    {
        if (file == "pippin.character.json") {
            return make_character_json("Pippin", 55);
        }
        return file + " contents";
    }

    // Step 1: writes the backup of everything the restore replaces, and an older one.
    void back_up() const
    {
        write_file(lib / ARCHIVE / "replaced-account-1700000000-55/pippin.obj", "older");
        for (const std::string& file : ACCOUNT_FILES) {
            write_file(lib / BACKUP / file, account_contents(file));
        }
        write_file(lib / BACKUP / "pippin.obj", "played-objects");
        write_file(lib / BACKUP / "pippin.exploits", "played-exploits");
    }

    // Moves a file to its name with suffix added.
    void set_aside(const fs::path& file, const std::string& suffix) const
    {
        std::error_code error;
        fs::rename(lib / file, lib / (file.string() + suffix), error);
        ASSERT_FALSE(error) << error.message();
    }

    // Step 3: copies the archived files to their live places.
    void copy_archived_files() const
    {
        write_file(lib / "players/P-T/pippin.20.1.55.1000.0", ARCHIVED_PLAYER);
        write_file(lib / "plrobjs/P-T/pippin.obj", "archived-objects");
    }

    // Expects a restore, with and without --unlink, to change nothing and to name each pending file
    // and the newest backup, but no account.
    void expect_refused(const std::vector<std::string>& pending_files) const
    {
        const std::map<std::string, std::string> before = read_tree(lib);
        for (const bool unlink : { true, false }) {
            SCOPED_TRACE(unlink);
            const RestoreRun run = restore_pippin(lib, unlink);
            EXPECT_EQ(run.status, rotstool::EXIT_CODE_FAILURE);
            EXPECT_NE(run.errors.find("interrupted"), std::string::npos) << run.errors;
            for (const std::string& pending_file : pending_files) {
                EXPECT_NE(run.errors.find("'" + pending_file + "'"), std::string::npos) << run.errors;
            }
            EXPECT_NE(run.errors.find("'" + std::string(BACKUP) + "'"), std::string::npos) << run.errors;
            EXPECT_EQ(run.errors.find("player@example.com"), std::string::npos) << run.errors;
            EXPECT_EQ(read_tree(lib), before);
        }
    }

    static constexpr char ACCOUNT[] = "accounts/P-T/player@example.com"; // The owner's folder.
    static constexpr char ARCHIVE[] = "legacy_archive/P-T/pippin"; // The character's archive.
    // The interrupted run's backup. By name it sorts before the older one.
    static constexpr char BACKUP[] = "legacy_archive/P-T/pippin/replaced-account-10700000000-55";
    const std::string ARCHIVED_PLAYER = make_legacy_player_text("Pippin", 55); // To be restored.
    // The character's files in the account's folder, in the order they are set aside.
    const std::vector<std::string> ACCOUNT_FILES {
        "pippin.character.json", "pippin.objects.json", "pippin.exploits.json", "pippin.migration.json"
    };

    ScopedTempDir temp; // Holds the lib.
    const fs::path lib = temp.path(); // The lib directory under test.
};

TEST_F(InterruptedRestore, IsRunAgainWithoutHelpWhenOnlyTheBackupWasWritten)
{
    back_up();
    const RestoreRun run = restore_pippin(lib, true);
    EXPECT_EQ(run.status, rotstool::EXIT_CODE_SUCCESS) << run.errors;
    EXPECT_EQ(read_file(lib / "plrobjs/P-T/pippin.obj"), "archived-objects");
}

TEST_F(InterruptedRestore, LeavesNoneOfTheCharactersFilesInTheAccountsFolderWhenNotInterrupted)
{
    const RestoreRun run = restore_pippin(lib, true);
    ASSERT_EQ(run.status, rotstool::EXIT_CODE_SUCCESS) << run.errors;
    const std::string backup_marker = "\tbackup=";
    const std::size_t backup_position = run.output.find(backup_marker);
    ASSERT_NE(backup_position, std::string::npos) << run.output;
    std::string backup_id = run.output.substr(backup_position + backup_marker.size());
    backup_id.pop_back(); // The end of the line.
    for (const std::string& file : ACCOUNT_FILES) {
        EXPECT_EQ(read_file(lib / ARCHIVE / backup_id / file), account_contents(file));
    }
    const std::map<std::string, std::string> left = read_tree(lib / ACCOUNT);
    EXPECT_EQ(left.size(), 1u);
    EXPECT_EQ(left.count("account.json"), 1u);
}

TEST_F(InterruptedRestore, IsRefusedWhileALiveFileIsSetAside)
{
    back_up();
    set_aside("plrobjs/P-T/pippin.obj", ".replaced-pending");
    expect_refused({ "plrobjs/P-T/pippin.obj.replaced-pending" });
    set_aside("exploits/P-T/pippin.exploits", ".replaced-pending");
    expect_refused({ "plrobjs/P-T/pippin.obj.replaced-pending", "exploits/P-T/pippin.exploits.replaced-pending" });
    copy_archived_files();
    expect_refused({ "plrobjs/P-T/pippin.obj.replaced-pending", "exploits/P-T/pippin.exploits.replaced-pending" });
}

TEST_F(InterruptedRestore, IsRefusedWhileAnAccountFileIsSetAsideAndCanBeUndoneByHand)
{
    back_up();
    set_aside("plrobjs/P-T/pippin.obj", ".replaced-pending");
    set_aside("exploits/P-T/pippin.exploits", ".replaced-pending");
    copy_archived_files();
    std::vector<std::string> pending_files {
        "plrobjs/P-T/pippin.obj.replaced-pending", "exploits/P-T/pippin.exploits.replaced-pending"
    };
    for (const std::string& file : ACCOUNT_FILES) {
        set_aside(ACCOUNT + ("/" + file), ".delete-pending");
        pending_files.push_back(file + ".delete-pending");
        expect_refused(pending_files);
    }

    // The steps docs/rotstool.md gives while the account still lists the character.
    std::error_code error;
    for (const std::string& file : ACCOUNT_FILES) {
        const fs::path original = lib / ACCOUNT / file;
        fs::rename(original.string() + ".delete-pending", original, error);
        ASSERT_FALSE(error) << error.message();
    }
    ASSERT_TRUE(fs::remove(lib / "players/P-T/pippin.20.1.55.1000.0", error)) << error.message();
    ASSERT_TRUE(fs::remove(lib / "plrobjs/P-T/pippin.obj", error)) << error.message();
    for (const std::string file : { "plrobjs/P-T/pippin.obj", "exploits/P-T/pippin.exploits" }) {
        fs::rename((lib / file).string() + ".replaced-pending", lib / file, error);
        ASSERT_FALSE(error) << error.message();
    }
    const RestoreRun run = restore_pippin(lib, true);
    EXPECT_EQ(run.status, rotstool::EXIT_CODE_SUCCESS) << run.errors;
    EXPECT_EQ(read_file(lib / "plrobjs/P-T/pippin.obj"), "archived-objects");
    EXPECT_FALSE(path_exists(lib / "exploits/P-T/pippin.exploits"));
}

TEST_F(InterruptedRestore, IsRefusedAfterTheUnlinkUntilItsLeftoversAreRemoved)
{
    back_up();
    set_aside("plrobjs/P-T/pippin.obj", ".replaced-pending");
    copy_archived_files();
    set_aside(std::string(ACCOUNT) + "/pippin.character.json", ".delete-pending");
    write_file(lib / ACCOUNT / "account.json", make_account_json("alpha", "player@example.com", ""));
    expect_refused({ "plrobjs/P-T/pippin.obj.replaced-pending", "pippin.character.json.delete-pending" });
}

TEST_F(InterruptedRestore, NamesAnInventorySetAsideInASubfolder)
{
    back_up();
    set_aside("plrobjs/P-T/pippin.obj", ".replaced-pending");
    write_file(lib / ACCOUNT / "old/pippin.objects.json.delete-pending", "objects");
    expect_refused({ "pippin.objects.json.delete-pending" });
}

TEST_F(InterruptedRestore, IsRefusedWhileACopyIsUnfinished)
{
    back_up();
    set_aside("plrobjs/P-T/pippin.obj", ".replaced-pending");
    set_aside("exploits/P-T/pippin.exploits", ".replaced-pending");
    write_file(lib / "players/P-T/.pippin.20.1.55.1000.0.restore-pending", "#pla");
    expect_refused({ "players/P-T/.pippin.20.1.55.1000.0.restore-pending", "plrobjs/P-T/pippin.obj.replaced-pending" });
}

// Writes a lib where Pippin is archived, on no account and without any live file.
void write_archived_pippin(const fs::path& lib)
{
    write_file(lib / "legacy_archive/P-T/pippin/1000-55/players/pippin.20.1.55.1000.0", make_legacy_player_text("Pippin", 55));
    write_file(lib / "legacy_archive/P-T/pippin/1000-55/plrobjs/pippin.obj", "archived-objects");
    write_file(lib / "accounts/P-T/player@example.com/account.json", make_account_json("alpha", "player@example.com", ""));
}

TEST(RotstoolLegacyCommands, RestoreOfAnUnownedCharacterRefusesAnUnfinishedCopyUntilItIsRemoved)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    write_archived_pippin(lib);
    const fs::path unfinished = lib / "plrobjs/P-T/.pippin.obj.restore-pending";
    write_file(unfinished, "arch");
    const std::map<std::string, std::string> before = read_tree(lib);
    const RestoreRun refused = restore_pippin(lib, false);
    EXPECT_EQ(refused.status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(refused.errors.find("'plrobjs/P-T/.pippin.obj.restore-pending'"), std::string::npos) << refused.errors;
    EXPECT_EQ(read_tree(lib), before);

    std::error_code error;
    ASSERT_TRUE(fs::remove(unfinished, error)) << error.message();
    const RestoreRun restored = restore_pippin(lib, false);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
    EXPECT_EQ(read_file(lib / "plrobjs/P-T/pippin.obj"), "archived-objects");
}

// The game renames the same way while it deletes a character, after copying it to players/ZZZ.
TEST(RotstoolLegacyCommands, RestoreWorksOnceTheGamesOwnPendingFilesAreMovedOut)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path() / "lib";
    write_archived_pippin(lib);
    const std::string character = make_character_json("Pippin", 55);
    write_file(lib / "players/ZZZ/pippin", character);
    const fs::path account_dir = lib / "accounts/P-T/player@example.com";
    const std::vector<std::string> pending_files {
        "pippin.character.json.delete-pending", "pippin.objects.json.delete-pending"
    };
    for (const std::string& file : pending_files) {
        write_file(account_dir / file, character);
    }
    const RestoreRun refused = restore_pippin(lib, false);
    EXPECT_EQ(refused.status, rotstool::EXIT_CODE_FAILURE);
    for (const std::string& file : pending_files) {
        EXPECT_NE(refused.errors.find("'" + file + "'"), std::string::npos) << refused.errors;
    }
    EXPECT_NE(refused.errors.find("there is no account backup"), std::string::npos) << refused.errors;

    // The steps docs/rotstool.md gives for files the game left.
    for (const std::string& file : pending_files) {
        std::error_code error;
        fs::rename(account_dir / file, temp.path() / file, error);
        ASSERT_FALSE(error) << error.message();
    }
    const RestoreRun restored = restore_pippin(lib, false);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
    EXPECT_EQ(read_file(lib / "plrobjs/P-T/pippin.obj"), "archived-objects");
}

TEST(RotstoolLegacyCommands, RestoreIgnoresPendingFilesOfOtherCharactersAndSaysWhenThereIsNoBackup)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    write_file(lib / "legacy_archive/P-T/pippin/1000-55/players/pippin", make_legacy_player_text("Pippin", 55));
    write_file(lib / "plrobjs/P-T/sam.obj.replaced-pending", "sam");
    write_file(lib / "accounts/P-T/player@example.com/sam.character.json.delete-pending", "sam");
    const fs::path leftover = lib / "accounts/P-T/player@example.com/pippin.exploits.json.delete-pending";
    write_file(leftover, "pippin");
    const RestoreRun refused = restore_pippin(lib, false);
    EXPECT_EQ(refused.status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(refused.errors.find("'pippin.exploits.json.delete-pending'"), std::string::npos) << refused.errors;
    EXPECT_NE(refused.errors.find("no account backup"), std::string::npos) << refused.errors;
    EXPECT_EQ(refused.errors.find("sam."), std::string::npos) << refused.errors;

    std::error_code error;
    ASSERT_TRUE(fs::remove(leftover, error)) << error.message();
    const RestoreRun restored = restore_pippin(lib, false);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
}

TEST(RotstoolLegacyCommands, RestoreRefusesAnInterruptedRenameWithoutExposingTheAccountEmail)
{
    // Expected refusal detail for one character-rename.pending file fixture.
    struct RenameCase {
        std::string contents; // Raw bytes written to character-rename.pending.
        std::string expected_detail; // Substring expected in stderr.
    };

    const std::array<RenameCase, 5> blocking_cases {
        RenameCase { "pippin\nnewname\n", "'character-rename.pending' (renaming pippin to newname)" },
        RenameCase { "oldname\npippin\n", "'character-rename.pending' (renaming oldname to pippin)" },
        RenameCase { "", "'character-rename.pending' (unreadable rename record)" },
        RenameCase { "pippin\n", "'character-rename.pending' (unreadable rename record)" },
        RenameCase { "pippin\n   \n", "'character-rename.pending' (unreadable rename record)" }
    };
    for (const RenameCase& rename_case : blocking_cases) {
        SCOPED_TRACE(rename_case.contents);
        ScopedTempDir temp;
        const fs::path lib = temp.path();
        write_archived_pippin(lib);
        const fs::path rename_record = lib / "accounts/P-T/player@example.com/character-rename.pending";
        write_file(rename_record, rename_case.contents);
        const std::map<std::string, std::string> before = read_tree(lib);

        const RestoreRun refused = restore_pippin(lib, false);
        EXPECT_EQ(refused.status, rotstool::EXIT_CODE_FAILURE);
        EXPECT_NE(refused.errors.find(rename_case.expected_detail), std::string::npos) << refused.errors;
        EXPECT_EQ(refused.errors.find("player@example.com"), std::string::npos) << refused.errors;
        EXPECT_EQ(read_tree(lib), before);

        std::error_code error;
        ASSERT_TRUE(fs::remove(rename_record, error)) << error.message();
        const RestoreRun restored = restore_pippin(lib, false);
        EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
    }
}

TEST(RotstoolLegacyCommands, RestoreIgnoresAnInterruptedRenameOfAnotherCharacter)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    write_archived_pippin(lib);
    const fs::path rename_record = lib / "accounts/P-T/player@example.com/character-rename.pending";
    write_file(rename_record, "legolas\ngimli\n");

    const RestoreRun restored = restore_pippin(lib, false);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
    EXPECT_EQ(read_file(rename_record), "legolas\ngimli\n");
}

TEST(RotstoolLegacyCommands, RestoreOfAnUnownedCharacterRefusesALaterSavesFiles)
{
    for (const std::string file : { "plrobjs/P-T/pippin.obj", "exploits/P-T/pippin.exploits" }) {
        SCOPED_TRACE(file);
        ScopedTempDir temp;
        const fs::path lib = temp.path();
        write_file(lib / "legacy_archive/P-T/pippin/1000-55/players/pippin", make_legacy_player_text("Pippin", 55));
        write_file(lib / file, "from a later save");
        const std::map<std::string, std::string> before = read_tree(lib);
        const RestoreRun run = restore_pippin(lib, false);
        EXPECT_EQ(run.status, rotstool::EXIT_CODE_FAILURE);
        EXPECT_NE(run.errors.find("move it aside to restore"), std::string::npos) << run.errors;
        EXPECT_EQ(read_tree(lib), before);
    }
}

TEST(RotstoolLegacyCommands, RestoreChecksTheIdOfAnArchivedNameWithEmptyFields)
{
    ScopedTempDir temp;
    const fs::path lib = temp.path();
    const std::string text_without_id = "#player\nname        Pippin\nend\n";
    write_file(lib / "legacy_archive/P-T/pippin/1000-0/players/pippin..1.55.1000.0", text_without_id);
    write_file(lib / "players/P-T/sam.20.1.55.1000.0", make_legacy_player_text("Sam", 55));
    const RestoreRun refused = restore_pippin(lib, false);
    EXPECT_EQ(refused.status, rotstool::EXIT_CODE_FAILURE);
    EXPECT_NE(refused.errors.find("idnum 55 is already in use by live legacy character 'sam'"), std::string::npos)
        << refused.errors;

    std::error_code error;
    ASSERT_TRUE(fs::remove(lib / "players/P-T/sam.20.1.55.1000.0", error)) << error.message();
    const RestoreRun restored = restore_pippin(lib, false);
    EXPECT_EQ(restored.status, rotstool::EXIT_CODE_SUCCESS) << restored.errors;
    EXPECT_EQ(read_file(lib / "players/P-T/pippin..1.55.1000.0"), text_without_id);
}

} // namespace
