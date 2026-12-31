#include "rots/legacy_archive/legacy_character_archive.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Creates and removes an isolated temporary directory for one test case.
class ScopedTempDir {
public:
    // Creates a unique scratch directory under the system temp folder.
    ScopedTempDir()
    {
        static std::atomic<unsigned long long> counter { 0 };
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        const std::chrono::steady_clock::duration elapsed = now.time_since_epoch();
        const std::chrono::steady_clock::rep tick = elapsed.count();
        const unsigned long long sequence = counter.fetch_add(1);
        std::error_code temp_error;
        const fs::path base = fs::temp_directory_path(temp_error);
        EXPECT_FALSE(temp_error) << temp_error.message();
        const std::string tick_text = std::to_string(tick);
        const std::string sequence_text = std::to_string(sequence);
        path_ = base / ("rots-legacy-archive-test-" + tick_text + "-" + sequence_text);
        std::error_code create_error;
        fs::create_directories(path_, create_error);
        EXPECT_FALSE(create_error) << create_error.message();
    }

    // Removes the scratch directory and all of its contents.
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

TEST(LegacyCharacterArchive, PortableSegmentEncodingRoundTripsReservedAndPrefixedNames)
{
    const std::vector<std::string> names = {
        "",
        "u-",
        "U-",
        "con",
        "COM1",
        "nul.1.2.3.4.5",
        "lpt9.obj",
        "con .obj",
        "u-arwen",
        "U-Con",
        "aragorn",
        "frodo.20.1.42.170000.0",
        "console",
        "com0",
        "com10",
        "lpt0"
    };

    for (const std::string& name : names) {
        const std::string encoded = legacy_archive::encode_portable_segment(name);
        const std::string decoded = legacy_archive::decode_portable_segment(encoded);
        EXPECT_EQ(decoded, name) << "encoded=" << encoded;
    }

    EXPECT_EQ(legacy_archive::encode_portable_segment("con"), "u-con");
    EXPECT_EQ(legacy_archive::encode_portable_segment("nul.1.2"), "u-nul.1.2");
    EXPECT_EQ(legacy_archive::encode_portable_segment("u-arwen"), "u-u-arwen");
    EXPECT_EQ(legacy_archive::encode_portable_segment("console"), "console");
    EXPECT_EQ(legacy_archive::encode_portable_segment("aragorn"), "aragorn");
    EXPECT_EQ(legacy_archive::encode_portable_segment("com0"), "u-com0");
}

TEST(LegacyCharacterArchive, EscapesEveryDeviceNameAndNoOthers)
{
    const std::array<std::string_view, 18> device_names {
        "con", "prn", "aux", "nul", "com1", "com5", "com9", "lpt1",
        "lpt9", "com0", "lpt0", "conin$", "conout$", "CON", "con.obj", "con .obj", "COM0.obj",
        "Aux.1.2.3.4.5"
    };
    for (const std::string_view device : device_names) {
        const std::string expected = "u-" + std::string(device);
        EXPECT_EQ(legacy_archive::encode_portable_segment(device), expected);
    }

    const std::array<std::string_view, 6> ordinary_names {
        "com10", "com", "lptx", "conx", "conin", "nul-l"
    };
    for (const std::string_view name : ordinary_names) {
        EXPECT_EQ(legacy_archive::encode_portable_segment(name), name);
    }
}

// Unescaped folders for com0, lpt0, conin$, and conout$ remain readable alongside escaped ones.
TEST(LegacyCharacterArchive, StoresNewBundlesEscapedAndRestoresOnesStoredUnescaped)
{
    const std::vector<std::string> unescaped_names { "com0", "lpt0", "conin$", "conout$" };
    for (const std::string& name : unescaped_names) {
        SCOPED_TRACE(name);
        ScopedTempDir temp;
        const fs::path root = temp.path();
        const fs::path archive_dir = legacy_archive::character_archive_directory(root, name);
        const fs::path bucket_dir = archive_dir.parent_path();
        const fs::path bucket_name = bucket_dir.filename();
        const std::string bucket = bucket_name.string();
        const fs::path old_folder = root / "legacy_archive" / bucket / name;
        const fs::path new_folder = root / "legacy_archive" / bucket / ("u-" + name);
        const std::string old_file = name + ".20.1.42.1000.0";
        const std::string new_file = name + ".21.1.42.1000.0";
        write_file(old_folder / "1000-42/players" / old_file, "old");
        write_file(old_folder / "1000-42/plrobjs" / (name + ".obj"), "old-items");

        // The old folder already uses the ID 1000-42.
        const fs::path live_file = root / "players" / bucket / new_file;
        write_file(live_file, "new");
        const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
            = legacy_archive::reserve_bundle(root, name, 1000, 42);
        ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
        legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
        EXPECT_EQ(reserved.bundle_dir, new_folder / "1000-42-2");

        const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived_outcome
            = legacy_archive::archive_files(reserved, { live_file, { }, { }, { } });
        ASSERT_TRUE(archived_outcome) << archived_outcome.error()->message;
        EXPECT_EQ(read_file(new_folder / "1000-42-2/players" / ("u-" + new_file)), "new");

        const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
            = legacy_archive::list_bundles(root, name);
        ASSERT_TRUE(listed) << listed.error()->message;
        const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
        ASSERT_EQ(bundles.size(), 2u);
        EXPECT_EQ(bundles[0].bundle_dir, old_folder / "1000-42");
        EXPECT_EQ(bundles[0].idnum, 42);
        EXPECT_EQ(bundles[1].bundle_dir, new_folder / "1000-42-2");

        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> first_restore
            = legacy_archive::restore_bundle(root, name, "1000-42");
        ASSERT_TRUE(first_restore) << first_restore.error()->message;
        EXPECT_EQ(read_file(root / "players" / bucket / old_file), "old");
        EXPECT_EQ(read_file(root / "plrobjs" / bucket / (name + ".obj")), "old-items");
        std::error_code error;
        ASSERT_TRUE(fs::remove(root / "players" / bucket / old_file, error)) << error.message();
        ASSERT_TRUE(fs::remove(root / "plrobjs" / bucket / (name + ".obj"), error)) << error.message();
        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> second_restore
            = legacy_archive::restore_bundle(root, name, "1000-42-2");
        ASSERT_TRUE(second_restore) << second_restore.error()->message;
        EXPECT_EQ(read_file(live_file), "new");
    }
}

TEST(LegacyCharacterArchive, GivesAnAccountBackupAnIdTheUnescapedFolderDoesNotUse)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    write_file(root / "legacy_archive/A-E/com0/replaced-account-1000-42/com0.character.json", "old");
    const fs::path source = root / "com0.character.json";
    write_file(source, "new");
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> backed_up
        = legacy_archive::backup_replaced_account_files(root, "com0", 1000, 42, { source });
    ASSERT_TRUE(backed_up) << backed_up.error()->message;
    const legacy_archive::AccountBackupResult& backup = *backed_up.value();
    EXPECT_EQ(backup.backup_dir, root / "legacy_archive/A-E/u-com0/replaced-account-1000-42-2");
    EXPECT_EQ(read_file(backup.backup_dir / "u-com0.character.json"), "new");
}

TEST(LegacyCharacterArchive, FindsTheNewestAccountBackupInEitherFolderByTheNumbersInItsName)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const legacy_archive::ArchiveOutcome<fs::path> none
        = legacy_archive::find_newest_account_backup(root, "com0");
    ASSERT_TRUE(none);
    EXPECT_TRUE(none.value()->empty());

    // Each of these is newer than the ones before it.
    const std::vector<std::string> backups {
        "com0/replaced-account-900-42", "u-com0/replaced-account-1000-42",
        "com0/replaced-account-1000-42-2", "com0/replaced-account-1000-42-10",
        "u-com0/replaced-account-1001-7"
    };
    write_file(root / "legacy_archive/A-E/com0/2000-42/players/com0", "a bundle, not a backup");
    write_file(root / "legacy_archive/A-E/com0/replaced-account-later/com0.obj", "no numbers");
    for (const std::string& backup : backups) {
        write_file(root / "legacy_archive/A-E" / backup / "com0.obj", "items");
        const legacy_archive::ArchiveOutcome<fs::path> newest
            = legacy_archive::find_newest_account_backup(root, "Com0");
        ASSERT_TRUE(newest) << newest.error()->message;
        EXPECT_EQ(*newest.value(), root / "legacy_archive/A-E" / backup);
    }
}

TEST(LegacyCharacterArchive, BreaksATieBetweenAccountBackupsTheSameWayEverywhere)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path bucket = root / "legacy_archive/A-E";
    constexpr int LARGEST_ID = 20;
    for (int player_id = 1; player_id <= LARGEST_ID; ++player_id) {
        write_file(bucket / "com0" / ("replaced-account-1000-" + std::to_string(player_id)) / "com0.obj", "items");
    }
    const legacy_archive::ArchiveOutcome<fs::path> largest_id
        = legacy_archive::find_newest_account_backup(root, "com0");
    ASSERT_TRUE(largest_id) << largest_id.error()->message;
    EXPECT_EQ(*largest_id.value(), bucket / "com0/replaced-account-1000-20");

    // The same name in both folders leaves only the path to decide.
    write_file(bucket / "u-com0/replaced-account-1000-20/u-com0.obj", "items");
    const legacy_archive::ArchiveOutcome<fs::path> later_path
        = legacy_archive::find_newest_account_backup(root, "com0");
    ASSERT_TRUE(later_path) << later_path.error()->message;
    EXPECT_EQ(*later_path.value(), bucket / "u-com0/replaced-account-1000-20");
}

TEST(LegacyCharacterArchive, CountsOnlyRealFoldersAsAccountBackups)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path folder = root / "legacy_archive/P-T/pippin";
    write_file(folder / "replaced-account-1000-42/pippin.obj", "items");
    write_file(folder / "replaced-account-2000-42", "a file");
    const legacy_archive::ArchiveOutcome<fs::path> beside_file
        = legacy_archive::find_newest_account_backup(root, "pippin");
    ASSERT_TRUE(beside_file) << beside_file.error()->message;
    EXPECT_EQ(*beside_file.value(), folder / "replaced-account-1000-42");

    std::error_code error;
    fs::create_directory_symlink(folder / "replaced-account-1000-42", folder / "replaced-account-3000-42", error);
    if (error) {
        GTEST_SKIP() << "This host does not allow links: " << error.message();
    }
    const legacy_archive::ArchiveOutcome<fs::path> beside_link
        = legacy_archive::find_newest_account_backup(root, "pippin");
    ASSERT_TRUE(beside_link) << beside_link.error()->message;
    EXPECT_EQ(*beside_link.value(), folder / "replaced-account-1000-42");
}

TEST(LegacyCharacterArchive, RefusesABundleIdFoundInBothFoldersOfACharacter)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    write_file(root / "legacy_archive/A-E/com0/1000-42/players/com0", "old");
    write_file(root / "legacy_archive/A-E/u-com0/1000-42/players/u-com0", "new");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "com0");
    ASSERT_TRUE(listed) << listed.error()->message;
    EXPECT_EQ(listed.value()->size(), 2u);

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored
        = legacy_archive::restore_bundle(root, "com0", "1000-42");
    ASSERT_FALSE(restored);
    EXPECT_EQ(restored.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_NE(restored.error()->message.find("exists twice"), std::string::npos)
        << restored.error()->message;
    EXPECT_FALSE(path_exists(root / "players/A-E/com0"));
}

TEST(LegacyCharacterArchive, LooksForNoUnescapedFolderUnderANameThatWasAlwaysEscaped)
{
    const std::vector<std::pair<std::string, fs::path>> cases
        = { { "u-com0", "U-Z/u-com0" }, { "aragorn", "A-E/u-aragorn" } };
    for (const auto& [name, other_folder] : cases) {
        SCOPED_TRACE(name);
        ScopedTempDir temp;
        const fs::path root = temp.path();
        write_file(root / "legacy_archive" / other_folder / "1000-42/players" / name, "other");
        const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
            = legacy_archive::list_bundles(root, name);
        ASSERT_TRUE(listed) << listed.error()->message;
        EXPECT_TRUE(listed.value()->empty());
    }
}

TEST(LegacyCharacterArchive, RefusesALinkInPlaceOfTheUnescapedFolder)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    write_file(root / "elsewhere/1000-42/players/com0", "old");
    std::error_code error;
    fs::create_directories(root / "legacy_archive/A-E", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink(root / "elsewhere", root / "legacy_archive/A-E/com0", error);
    if (error) {
        GTEST_SKIP() << "This host does not allow links: " << error.message();
    }

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "com0");
    ASSERT_FALSE(listed);
    EXPECT_EQ(listed.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored
        = legacy_archive::restore_bundle(root, "com0", "1000-42");
    ASSERT_FALSE(restored);
    EXPECT_EQ(restored.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved
        = legacy_archive::reserve_bundle(root, "com0", 1000, 42);
    ASSERT_FALSE(reserved);
    EXPECT_EQ(reserved.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    EXPECT_FALSE(path_exists(root / "legacy_archive/A-E/u-com0"));
}

TEST(LegacyCharacterArchive, NeverAddsASecondCopyOfAFileToABundleHoldingItUnescaped)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path bundle_dir = root / "legacy_archive/A-E/com0/1000-42";
    write_file(bundle_dir / "players/com0", "stuck");
    const fs::path live_player = root / "players/A-E/com0";
    write_file(live_player, "live");
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> reused
        = legacy_archive::archive_remaining_files_into_bundle(
            bundle_dir, "1000-42", { live_player, { }, { }, { } });
    ASSERT_FALSE(reused);
    EXPECT_EQ(reused.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_NE(reused.error()->message.find("second copy"), std::string::npos)
        << reused.error()->message;
    EXPECT_EQ(read_file(live_player), "live");
    EXPECT_EQ(read_file(bundle_dir / "players/com0"), "stuck");
    EXPECT_FALSE(path_exists(bundle_dir / "players/u-com0"));
}

TEST(LegacyCharacterArchive, FoldsOnlyAsciiCapitalsInNamesAndPrefixes)
{
    EXPECT_EQ(legacy_archive::encode_portable_segment("COM1"), "u-COM1");
    EXPECT_EQ(legacy_archive::encode_portable_segment("U-Con"), "u-U-Con");
    EXPECT_EQ(legacy_archive::encode_portable_segment("u"), "u");
    // The bytes of a capital E with an acute accent are not ASCII capitals.
    EXPECT_EQ(legacy_archive::encode_portable_segment("\xC3\x89owyn"), "\xC3\x89owyn");

    const fs::path root = "lib";
    const fs::path expected = root / "legacy_archive" / "A-E" / "aragorn";
    EXPECT_EQ(legacy_archive::character_archive_directory(root, " \t\v\fARAgorn\r\n "), expected);
    const fs::path accented = root / "legacy_archive" / "ZZZ" / "\xC3\x89owyn";
    EXPECT_EQ(legacy_archive::character_archive_directory(root, "\xC3\x89OWYN"), accented);
}

TEST(LegacyCharacterArchive, RestoreRefusesALiveFileWhoseNameDiffersOnlyInCase)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    write_file(root / "legacy_archive/A-E/aragorn/1000-1/players/aragorn", "archived");
    write_file(root / "players/A-E/ARAGORN.20.1.42.1000.0", "live");

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored
        = legacy_archive::restore_bundle(root, "aragorn", "1000-1");
    ASSERT_FALSE(restored);
    EXPECT_EQ(restored.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_NE(restored.error()->message.find("live legacy player file"), std::string::npos)
        << restored.error()->message;
}

TEST(LegacyCharacterArchive, ReserveArchiveListRestoreAndRollbackPreserveBytes)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path player_path = root / "players/A-E/con.20.1.42.170000.0";
    const fs::path stale_flat_path = root / "players/A-E/con";
    const fs::path obj_path = root / "plrobjs/A-E/con.obj";
    const fs::path exploit_path = root / "exploits/A-E/con.exploits";
    write_file(player_path, "player-bytes");
    write_file(stale_flat_path, "flat-bytes");
    write_file(obj_path, "obj-bytes");
    write_file(exploit_path, "exploit-bytes");

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(root, "con", 1700000000, 42);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
    EXPECT_TRUE(reserved.active);
    EXPECT_EQ(reserved.bundle_id, "1700000000-42");

    const legacy_archive::LegacyFileSet sources {
        player_path,
        stale_flat_path,
        obj_path,
        exploit_path
    };
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived_outcome
        = legacy_archive::archive_files(reserved, sources);
    ASSERT_TRUE(archived_outcome) << archived_outcome.error()->message;
    legacy_archive::ArchivedBundle archived = *archived_outcome.value();
    EXPECT_FALSE(reserved.active);
    EXPECT_EQ(archived.moved_files.size(), 4u);
    EXPECT_FALSE(path_exists(player_path));
    EXPECT_FALSE(path_exists(stale_flat_path));
    EXPECT_FALSE(path_exists(obj_path));
    EXPECT_FALSE(path_exists(exploit_path));
    EXPECT_EQ(read_file(archived.bundle_dir / "players/u-con.20.1.42.170000.0"), "player-bytes");
    EXPECT_EQ(read_file(archived.bundle_dir / "players/u-con"), "flat-bytes");
    EXPECT_EQ(read_file(archived.bundle_dir / "plrobjs/u-con.obj"), "obj-bytes");
    EXPECT_EQ(read_file(archived.bundle_dir / "exploits/u-con.exploits"), "exploit-bytes");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "con");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 1u);
    EXPECT_EQ(bundles[0].bundle_id, "1700000000-42");
    EXPECT_EQ(bundles[0].idnum, 42L);
    const std::vector<std::string> expected_files = {
        "exploits/u-con.exploits",
        "players/u-con",
        "players/u-con.20.1.42.170000.0",
        "plrobjs/u-con.obj"
    };
    EXPECT_EQ(bundles[0].relative_files, expected_files);

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored_outcome
        = legacy_archive::restore_bundle(root, "con", "1700000000-42");
    ASSERT_TRUE(restored_outcome) << restored_outcome.error()->message;
    const legacy_archive::RestoreResult& restored = *restored_outcome.value();
    EXPECT_EQ(restored.restored_files.size(), 4u);
    EXPECT_EQ(read_file(player_path), "player-bytes");
    EXPECT_EQ(read_file(stale_flat_path), "flat-bytes");
    EXPECT_EQ(read_file(obj_path), "obj-bytes");
    EXPECT_EQ(read_file(exploit_path), "exploit-bytes");
    EXPECT_TRUE(path_exists(archived.bundle_dir / "players/u-con.20.1.42.170000.0"));

    // Restoring again refuses to overwrite existing live files.
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> duplicate_restore
        = legacy_archive::restore_bundle(root, "con", "1700000000-42");
    ASSERT_FALSE(duplicate_restore);
    EXPECT_EQ(duplicate_restore.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_FALSE(duplicate_restore.error()->message.empty());
    EXPECT_EQ(read_file(player_path), "player-bytes");

    // Remove restored live files and verify rollback restores all 4 originals and clears bundle dir.
    for (const fs::path& restored_file : restored.restored_files) {
        std::error_code remove_error;
        fs::remove(restored_file, remove_error);
        ASSERT_FALSE(remove_error) << remove_error.message();
    }

    const legacy_archive::ArchiveOutcome<legacy_archive::RollbackResult> rolled_back
        = legacy_archive::rollback_archived_bundle(archived);
    ASSERT_TRUE(rolled_back) << rolled_back.error()->message;
    EXPECT_TRUE(archived.moved_files.empty());
    EXPECT_FALSE(path_exists(archived.bundle_dir));
    EXPECT_EQ(read_file(player_path), "player-bytes");
    EXPECT_EQ(read_file(stale_flat_path), "flat-bytes");
    EXPECT_EQ(read_file(obj_path), "obj-bytes");
    EXPECT_EQ(read_file(exploit_path), "exploit-bytes");
}

TEST(LegacyCharacterArchive, ArchiveFilesRollsBackOnFailureAndRejectsDuplicateEncodedNames)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path player_path = root / "players/A-E/con";
    const fs::path colliding_flat = root / "other/con";
    write_file(player_path, "primary-player");
    write_file(colliding_flat, "colliding-player");

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(root, "con", 1700000000, 42);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
    const fs::path bundle_dir = reserved.bundle_dir;

    const legacy_archive::LegacyFileSet colliding_sources {
        player_path,
        colliding_flat,
        { },
        { }
    };
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived
        = legacy_archive::archive_files(reserved, colliding_sources);
    ASSERT_FALSE(archived);
    EXPECT_EQ(archived.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_FALSE(archived.error()->message.empty());
    EXPECT_TRUE(archived.error()->unrestored_files.empty());
    EXPECT_FALSE(reserved.active);
    EXPECT_FALSE(path_exists(bundle_dir));
    EXPECT_EQ(read_file(player_path), "primary-player");
    EXPECT_EQ(read_file(colliding_flat), "colliding-player");
}

TEST(LegacyCharacterArchive, RollbackPartialFailureRetainsUnrestoredEntriesAndBundle)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path player_path = root / "players/A-E/gimli.20.1.7.170000.0";
    const fs::path obj_path = root / "plrobjs/A-E/gimli.obj";
    write_file(player_path, "original-player");
    write_file(obj_path, "original-obj");

    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(root, "gimli", 1700000000, 7);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived_outcome
        = legacy_archive::archive_files(reserved, { player_path, { }, obj_path, { } });
    ASSERT_TRUE(archived_outcome) << archived_outcome.error()->message;
    legacy_archive::ArchivedBundle archived = *archived_outcome.value();

    // Occupy the original player path so rollback refuses to overwrite it.
    write_file(player_path, "newer-live-player");
    const legacy_archive::ArchiveOutcome<legacy_archive::RollbackResult> rolled_back
        = legacy_archive::rollback_archived_bundle(archived);
    ASSERT_FALSE(rolled_back);
    EXPECT_EQ(rolled_back.error()->code, legacy_archive::ArchiveError::ROLLBACK_INCOMPLETE);
    EXPECT_FALSE(rolled_back.error()->message.empty());
    ASSERT_EQ(rolled_back.error()->unrestored_files.size(), 1u);
    EXPECT_EQ(rolled_back.error()->unrestored_files[0].original_path, player_path);
    EXPECT_EQ(read_file(player_path), "newer-live-player");
    EXPECT_TRUE(path_exists(archived.bundle_dir));
    ASSERT_EQ(archived.moved_files.size(), 1u);
    EXPECT_EQ(archived.moved_files[0].original_path, player_path);
    EXPECT_EQ(read_file(archived.moved_files[0].archived_path), "original-player");
    EXPECT_EQ(read_file(obj_path), "original-obj");
}

TEST(LegacyCharacterArchive, ListBundlesSortsNumericallyAndSkipsBackupsAndEmptyDirs)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path char_dir = legacy_archive::character_archive_directory(root, "aragorn");

    std::error_code error;
    fs::create_directories(char_dir / "1700000000-1", error);
    ASSERT_FALSE(error) << error.message();
    write_file(char_dir / "900-10/players/aragorn.20.1.10.900.0", "early");
    write_file(char_dir / "1000-2/players/aragorn.20.1.2.1000.0", "mid");
    write_file(char_dir / "1000-2-2/players/aragorn.20.1.2.1000.0", "seq2");
    write_file(char_dir / "1000-2-10/players/aragorn.20.1.2.1000.0", "seq10");
    write_file(char_dir / "replaced-account-1000-2/aragorn.character.json", "{}");
    write_file(char_dir / "unrelated-dir/players/aragorn.20.1.2.1000.0", "skip");
    write_file(char_dir / "1000-2-0/players/aragorn.20.1.2.1000.0", "invalid-seq-zero");
    write_file(char_dir / "1000-2-3-4/players/aragorn.20.1.2.1000.0", "invalid-extra-part");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "aragorn");
    ASSERT_TRUE(listed) << listed.error()->message;
    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    ASSERT_EQ(bundles.size(), 4u);
    EXPECT_EQ(bundles[0].bundle_id, "900-10");
    EXPECT_EQ(bundles[1].bundle_id, "1000-2");
    EXPECT_EQ(bundles[2].bundle_id, "1000-2-2");
    EXPECT_EQ(bundles[3].bundle_id, "1000-2-10");
}

TEST(LegacyCharacterArchive, BackupReplacedAccountFilesIsWriteOnceAndRefusesDuplicates)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();

    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> empty_outcome
        = legacy_archive::backup_replaced_account_files(
            root, "con", 1700000000, 42, { "", root / "missing.json" });
    ASSERT_TRUE(empty_outcome) << empty_outcome.error()->message;
    EXPECT_TRUE(empty_outcome.value()->backup_id.empty());
    const fs::path con_dir = legacy_archive::character_archive_directory(root, "con");
    EXPECT_FALSE(path_exists(con_dir));

    // Duplicate encoded basenames fail closed without creating the archive directory.
    const fs::path dup_first = root / "first/con.character.json";
    const fs::path dup_second = root / "second/con.character.json";
    write_file(dup_first, "one");
    write_file(dup_second, "two");
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> dup_outcome
        = legacy_archive::backup_replaced_account_files(
            root, "con", 1700000000, 42, { dup_first, dup_second });
    ASSERT_FALSE(dup_outcome);
    EXPECT_EQ(dup_outcome.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_NE(dup_outcome.error()->message.find("Duplicate account backup filename"), std::string::npos)
        << dup_outcome.error()->message;
    EXPECT_FALSE(path_exists(con_dir));

    const fs::path source_char = root / "accounts/A-E/player@example.com/con.character.json";
    const fs::path source_objs = root / "accounts/A-E/player@example.com/con.objects.json";
    write_file(source_char, "{\"char\":1}");
    write_file(source_objs, "{\"objs\":2}");

    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> first_outcome
        = legacy_archive::backup_replaced_account_files(
            root, "con", 1700000000, 42, { source_char, source_objs });
    ASSERT_TRUE(first_outcome) << first_outcome.error()->message;
    const legacy_archive::AccountBackupResult& first_backup = *first_outcome.value();
    EXPECT_EQ(first_backup.backup_id, "replaced-account-1700000000-42");
    EXPECT_EQ(first_backup.backed_up_files.size(), 2u);
    EXPECT_EQ(read_file(first_backup.backup_dir / "u-con.character.json"), "{\"char\":1}");
    EXPECT_EQ(read_file(first_backup.backup_dir / "u-con.objects.json"), "{\"objs\":2}");

    write_file(source_char, "{\"char\":2}");
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> second_outcome
        = legacy_archive::backup_replaced_account_files(
            root, "con", 1700000000, 42, { source_char });
    ASSERT_TRUE(second_outcome) << second_outcome.error()->message;
    const legacy_archive::AccountBackupResult& second_backup = *second_outcome.value();
    EXPECT_EQ(second_backup.backup_id, "replaced-account-1700000000-42-2");
    EXPECT_EQ(read_file(first_backup.backup_dir / "u-con.character.json"), "{\"char\":1}");
    EXPECT_EQ(read_file(second_backup.backup_dir / "u-con.character.json"), "{\"char\":2}");

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "con");
    ASSERT_TRUE(listed) << listed.error()->message;
    EXPECT_TRUE(listed.value()->empty());
}

TEST(LegacyCharacterArchive, ReleaseUnusedReservedBundleRemovesEmptyAndPreservesPopulated)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> first_reserved
        = legacy_archive::reserve_bundle(root, "gimli", -10, -5);
    ASSERT_TRUE(first_reserved) << first_reserved.error()->message;
    legacy_archive::ReservedBundle reserved = *first_reserved.value();
    EXPECT_EQ(reserved.bundle_id, "0-0");
    const fs::path bundle_dir = reserved.bundle_dir;
    ASSERT_TRUE(path_exists(bundle_dir));
    const legacy_archive::ArchiveStatus first_released
        = legacy_archive::release_reserved_bundle(reserved);
    ASSERT_TRUE(first_released) << first_released.error()->message;
    EXPECT_FALSE(reserved.active);
    EXPECT_FALSE(path_exists(bundle_dir));

    // Populated directory must stay intact on release.
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> second_reserved
        = legacy_archive::reserve_bundle(root, "gimli", 1000, 7);
    ASSERT_TRUE(second_reserved) << second_reserved.error()->message;
    reserved = *second_reserved.value();
    const fs::path populated_dir = reserved.bundle_dir;
    write_file(populated_dir / "players/gimli", "keep");
    const legacy_archive::ArchiveStatus second_released
        = legacy_archive::release_reserved_bundle(reserved);
    ASSERT_TRUE(second_released) << second_released.error()->message;
    EXPECT_FALSE(reserved.active);
    EXPECT_TRUE(path_exists(populated_dir / "players/gimli"));
}

TEST(LegacyCharacterArchive, RestoreRefusesForeignBasenamesAndDuplicateDecodedTargets)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path char_dir = legacy_archive::character_archive_directory(root, "con");
    write_file(char_dir / "1000-1/players/other.20.1.1.1000.0", "wrong-owner");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> foreign_result
        = legacy_archive::restore_bundle(root, "con", "1000-1");
    ASSERT_FALSE(foreign_result);
    EXPECT_EQ(foreign_result.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    EXPECT_NE(foreign_result.error()->message.find("unexpected file"), std::string::npos)
        << foreign_result.error()->message;
    EXPECT_FALSE(path_exists(root / "players/A-E/other.20.1.1.1000.0"));

    // Valid player file plus colliding encoded/unencoded object filenames hit the duplicate guard.
    write_file(char_dir / "1000-2/players/u-con", "player");
    write_file(char_dir / "1000-2/plrobjs/con.obj", "raw");
    write_file(char_dir / "1000-2/plrobjs/u-con.obj", "escaped");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> duplicate_result
        = legacy_archive::restore_bundle(root, "con", "1000-2");
    ASSERT_FALSE(duplicate_result);
    EXPECT_EQ(duplicate_result.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_NE(duplicate_result.error()->message.find("duplicate destination"), std::string::npos)
        << duplicate_result.error()->message;
    EXPECT_FALSE(path_exists(root / "players/A-E/con"));
    EXPECT_FALSE(path_exists(root / "plrobjs/A-E/con.obj"));
}

TEST(LegacyCharacterArchive, RestoreDetectsLiveVersionedPlayerAndIgnoresNegativeFlags)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path char_dir = legacy_archive::character_archive_directory(root, "aragorn");
    write_file(char_dir / "1000-42/players/aragorn.20.1.42.1000.0", "archived");

    // Negative flags do not match the server's digits-only versioned filename check.
    write_file(root / "players/A-E/aragorn.20.1.42.1000.-1", "non-versioned");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> first_restore
        = legacy_archive::restore_bundle(root, "aragorn", "1000-42");
    EXPECT_TRUE(first_restore) << first_restore.error()->message;
    EXPECT_EQ(read_file(root / "players/A-E/aragorn.20.1.42.1000.0"), "archived");

    // A valid live versioned file (digits-only flags) refuses restoring a different version.
    std::error_code remove_error;
    fs::remove(root / "players/A-E/aragorn.20.1.42.1000.0", remove_error);
    ASSERT_FALSE(remove_error) << remove_error.message();
    write_file(root / "players/A-E/aragorn.20.1.42.1000.1", "live-other-version");
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> second_restore
        = legacy_archive::restore_bundle(root, "aragorn", "1000-42");
    ASSERT_FALSE(second_restore);
    EXPECT_EQ(second_restore.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_FALSE(second_restore.error()->message.empty());
    EXPECT_FALSE(path_exists(root / "players/A-E/aragorn.20.1.42.1000.0"));
}

TEST(LegacyCharacterArchive, RestoreCountsEverySavedVersionOfTheNameAsLive)
{
    // Expected live-conflict outcome for one candidate filename in players/A-E.
    struct NameCase {
        std::string file; // Name in players/A-E.
        bool live = false; // It stops a restore of aragorn.
    };
    const std::vector<NameCase> cases = {
        { "aragorn.1.2.42.4.5", true },
        { "aragorn.1.2.0.4.5", true },
        { "aragorn.1.2.99999999999999999999.4.5", true },
        { "aragorn.1.2." + std::string(80, '0') + "42.4.5", true },
        { "aragorn..2.42.4.5", true },
        { "aragorn.1.2..4.5", true },
        { "aragorn.1.2.42.4.", false },
        { "aragorn.x.y.42.z.w", false },
        { "aragorn.1.2.42.4", false },
        { "aragorn.1.2.42.4.5.6", false },
        { "aragorn.bak", false },
        { "aragornx.1.2.42.4.5", false },
    };
    for (const NameCase& name_case : cases) {
        ScopedTempDir temp;
        const fs::path root = temp.path();
        write_file(root / "legacy_archive/A-E/aragorn/1000-1/players/aragorn", "archived");
        write_file(root / "players/A-E" / name_case.file, "live");

        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored
            = legacy_archive::restore_bundle(root, "aragorn", "1000-1");
        const bool succeeded = static_cast<bool>(restored);
        std::string detail;
        if (!restored) {
            detail = restored.error()->message;
        }
        EXPECT_EQ(succeeded, !name_case.live) << name_case.file << ": " << detail;
    }
}

TEST(LegacyCharacterArchive, RestoresAnArchivedSaveWhoseNameHasEmptyFields)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path live = root / "players/A-E/aragorn..2.42.4.5";
    write_file(live, "player");
    legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved
        = legacy_archive::reserve_bundle(root, "aragorn", 1000, 42);
    ASSERT_TRUE(reserved);
    legacy_archive::ReservedBundle bundle = *reserved.value();
    ASSERT_TRUE(legacy_archive::archive_files(bundle, { live, { }, { }, { } }));
    ASSERT_FALSE(path_exists(live));

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restored
        = legacy_archive::restore_bundle(root, "aragorn", bundle.bundle_id);
    ASSERT_TRUE(restored) << restored.error()->message;
    EXPECT_EQ(read_file(live), "player");
}

TEST(LegacyCharacterArchive, RestoreRefusesALaterSavesFileThatTheBundleLacks)
{
    for (const std::string file : { "plrobjs/A-E/aragorn.obj", "exploits/A-E/aragorn.exploits" }) {
        SCOPED_TRACE(file);
        ScopedTempDir temp;
        const fs::path root = temp.path();
        write_file(root / "legacy_archive/A-E/aragorn/1000-1/players/aragorn", "archived");
        write_file(root / file, "from a later save");

        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> refused
            = legacy_archive::restore_bundle(root, "aragorn", "1000-1");
        EXPECT_FALSE(path_exists(root / "players/A-E/aragorn"));
        EXPECT_EQ(read_file(root / file), "from a later save");
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error()->code, legacy_archive::ArchiveError::CONFLICT);
        // Messages show the path as the host writes it.
        const std::string native_file = fs::path(file).make_preferred().string();
        EXPECT_NE(refused.error()->message.find(native_file), std::string::npos) << refused.error()->message;
        EXPECT_NE(refused.error()->message.find("may be left over from a save after the conversion; move it aside to restore"),
            std::string::npos)
            << refused.error()->message;

        std::error_code error;
        ASSERT_TRUE(fs::remove(root / file, error)) << error.message();
        EXPECT_TRUE(legacy_archive::restore_bundle(root, "aragorn", "1000-1"));
        EXPECT_FALSE(path_exists(root / file));
    }
}

TEST(LegacyCharacterArchive, RestoreRemovesTheFirstCopyWhenTheSecondFails)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path bundle_dir = root / "legacy_archive/A-E/aragorn/1000-1";
    write_file(bundle_dir / "exploits/aragorn.exploits", "exploits");
    write_file(bundle_dir / "players/aragorn", "player");
    std::error_code error;
    fs::permissions(bundle_dir / "players/aragorn", fs::perms::none, error);
    ASSERT_FALSE(error) << error.message();
    if (std::ifstream(bundle_dir / "players/aragorn")) {
        fs::permissions(bundle_dir / "players/aragorn", fs::perms::owner_all, error);
        GTEST_SKIP() << "This user or system ignores file permissions";
    }

    // Files are copied in the order of their names, so the exploits were already live.
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> refused
        = legacy_archive::restore_bundle(root, "aragorn", "1000-1");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error()->code, legacy_archive::ArchiveError::IO_FAILURE);
    EXPECT_FALSE(path_exists(root / "exploits/A-E/aragorn.exploits"));
    EXPECT_FALSE(path_exists(root / "players/A-E/aragorn"));
    EXPECT_EQ(read_file(bundle_dir / "exploits/aragorn.exploits"), "exploits");

    fs::permissions(bundle_dir / "players/aragorn", fs::perms::owner_all, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_TRUE(legacy_archive::restore_bundle(root, "aragorn", "1000-1"));
    EXPECT_EQ(read_file(root / "exploits/A-E/aragorn.exploits"), "exploits");
}

TEST(LegacyCharacterArchive, FindsAndKeepsTheCopiesAStoppedRestoreLeft)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    write_file(root / "legacy_archive/A-E/bob/1000-1/players/bob.1.2.42.4.5", "player");
    write_file(root / "legacy_archive/A-E/bob/1000-1/exploits/bob.exploits", "exploits");
    const legacy_archive::ArchiveOutcome<std::vector<fs::path>> none
        = legacy_archive::find_unfinished_copies(root, "bob");
    ASSERT_TRUE(none);
    EXPECT_TRUE(none.value()->empty());

    const std::vector<fs::path> unfinished {
        root / "players/A-E/.bob.1.2.42.4.5.restore-pending", root / "exploits/A-E/.bob.exploits.restore-pending"
    };
    for (const fs::path& file : unfinished) {
        write_file(file, "pl");
    }
    write_file(root / "players/A-E/.bobby.restore-pending", "another character's");
    write_file(root / "players/A-E/.bob.swp", "not a copy");
    const legacy_archive::ArchiveOutcome<std::vector<fs::path>> found
        = legacy_archive::find_unfinished_copies(root, "Bob");
    ASSERT_TRUE(found) << found.error()->message;
    EXPECT_EQ(*found.value(), unfinished);

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> refused
        = legacy_archive::restore_bundle(root, "bob", "1000-1");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_FALSE(path_exists(root / "exploits/A-E/bob.exploits"));
    for (const fs::path& file : unfinished) {
        EXPECT_EQ(read_file(file), "pl");
        std::error_code error;
        ASSERT_TRUE(fs::remove(file, error)) << error.message();
    }

    ASSERT_TRUE(legacy_archive::restore_bundle(root, "bob", "1000-1"));
    EXPECT_EQ(read_file(root / "players/A-E/bob.1.2.42.4.5"), "player");
    const legacy_archive::ArchiveOutcome<std::vector<fs::path>> after
        = legacy_archive::find_unfinished_copies(root, "bob");
    ASSERT_TRUE(after);
    EXPECT_TRUE(after.value()->empty());
}

TEST(LegacyCharacterArchive, RestoreNeverWritesThroughWhatStandsInPlaceOfAnUnfinishedCopy)
{
    // What the test puts where the restore makes its unfinished copy.
    enum class Obstacle {
        FOLDER, // An empty folder.
        DANGLING_LINK, // A link to a file that does not exist.
        LINK_TO_FILE // A link to an existing file.
    };
    for (const Obstacle obstacle : { Obstacle::FOLDER, Obstacle::DANGLING_LINK, Obstacle::LINK_TO_FILE }) {
        SCOPED_TRACE(static_cast<int>(obstacle));
        ScopedTempDir temp;
        const fs::path root = temp.path() / "lib";
        const fs::path outside = temp.path() / "outside";
        write_file(root / "legacy_archive/A-E/bob/1000-1/players/bob", "player");
        const fs::path unfinished = root / "players/A-E/.bob.restore-pending";
        std::error_code error;
        fs::create_directories(unfinished.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        if (obstacle == Obstacle::FOLDER) {
            ASSERT_TRUE(fs::create_directory(unfinished, error)) << error.message();
        } else {
            if (obstacle == Obstacle::LINK_TO_FILE) {
                write_file(outside, "someone else's");
            }
            fs::create_symlink(outside, unfinished, error);
            if (error) {
                GTEST_SKIP() << "This host does not allow links: " << error.message();
            }
        }

        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> refused
            = legacy_archive::restore_bundle(root, "bob", "1000-1");
        EXPECT_FALSE(path_exists(root / "players/A-E/bob"));
        EXPECT_TRUE(path_exists(unfinished));
        if (obstacle == Obstacle::LINK_TO_FILE) {
            EXPECT_EQ(read_file(outside), "someone else's");
        } else {
            EXPECT_FALSE(path_exists(outside));
        }
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH) << refused.error()->message;
    }
}

TEST(LegacyCharacterArchive, LooksForNoUnfinishedCopiesBehindALink)
{
    for (const std::string linked : { "players", "players/A-E" }) {
        SCOPED_TRACE(linked);
        ScopedTempDir temp;
        const fs::path root = temp.path() / "lib";
        write_file(root / "legacy_archive/A-E/bob/1000-1/players/bob", "player");
        const fs::path elsewhere = temp.path() / "elsewhere" / linked;
        write_file(temp.path() / "elsewhere/players/A-E/.bob.restore-pending", "pl");
        const fs::path link = root / linked;
        std::error_code error;
        fs::create_directories(link.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
        fs::create_directory_symlink(elsewhere, link, error);
        if (error) {
            GTEST_SKIP() << "This host does not allow links: " << error.message();
        }

        const legacy_archive::ArchiveOutcome<std::vector<fs::path>> found
            = legacy_archive::find_unfinished_copies(root, "bob");
        ASSERT_TRUE(found) << found.error()->message;
        EXPECT_TRUE(found.value()->empty());
        const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> refused
            = legacy_archive::restore_bundle(root, "bob", "1000-1");
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    }
}

TEST(LegacyCharacterArchive, FilesEachNameUnderItsFirstLetter)
{
    const fs::path root = "lib";
    const std::vector<std::pair<std::string, std::string>> cases = {
        { "Aragorn", "A-E" }, { "eowyn", "A-E" }, { "Frodo", "F-J" }, { "jago", "F-J" },
        { "kili", "K-O" }, { "Olog", "K-O" }, { "pippin", "P-T" }, { "Tom", "P-T" },
        { "Ugluk", "U-Z" }, { "zed", "U-Z" }, { " \tBob ", "A-E" }, { "9lives", "ZZZ" },
        { "_x", "ZZZ" }, { "", "ZZZ" }, { "\xC3\x89owyn", "ZZZ" }, { "@x", "ZZZ" }, { "[x", "ZZZ" }
    };
    for (const std::pair<std::string, std::string>& name_case : cases) {
        const fs::path directory
            = legacy_archive::character_archive_directory(root, name_case.first);
        const fs::path bucket_dir = directory.parent_path();
        EXPECT_EQ(bucket_dir.filename(), name_case.second) << name_case.first;
    }
}

TEST(LegacyCharacterArchive, ArchiveRemainingFilesReusesExistingBundleWithoutOverwriting)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path char_dir = legacy_archive::character_archive_directory(root, "faramir");
    const fs::path bundle_dir = char_dir / "1000-42";
    write_file(bundle_dir / "plrobjs/faramir.obj", "stuck-obj");

    const fs::path live_player = root / "players/F-J/faramir.20.1.42.1000.0";
    const fs::path live_exploits = root / "exploits/F-J/faramir.exploits";
    write_file(live_player, "live-player");
    write_file(live_exploits, "live-exploits");

    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> reused_outcome
        = legacy_archive::archive_remaining_files_into_bundle(
            bundle_dir, "1000-42", { live_player, { }, { }, live_exploits });
    ASSERT_TRUE(reused_outcome) << reused_outcome.error()->message;
    const legacy_archive::ArchivedBundle& reused = *reused_outcome.value();
    EXPECT_EQ(reused.bundle_id, "1000-42");
    EXPECT_EQ(reused.moved_files.size(), 2u);
    EXPECT_EQ(read_file(bundle_dir / "players/faramir.20.1.42.1000.0"), "live-player");
    EXPECT_EQ(read_file(bundle_dir / "plrobjs/faramir.obj"), "stuck-obj");
    EXPECT_EQ(read_file(bundle_dir / "exploits/faramir.exploits"), "live-exploits");
    EXPECT_FALSE(path_exists(live_player));
    EXPECT_FALSE(path_exists(live_exploits));

    // Second-file collision rolls back earlier moves from this call while keeping pre-existing files.
    const fs::path rollback_player = root / "other/faramir.20.1.42.1000.1";
    const fs::path dup_obj = root / "other/faramir.obj";
    write_file(rollback_player, "rollback-player");
    write_file(dup_obj, "dup-obj");
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> collision
        = legacy_archive::archive_remaining_files_into_bundle(
            bundle_dir, "1000-42", { rollback_player, { }, dup_obj, { } });
    ASSERT_FALSE(collision);
    EXPECT_EQ(collision.error()->code, legacy_archive::ArchiveError::CONFLICT);
    EXPECT_TRUE(collision.error()->unrestored_files.empty());
    EXPECT_EQ(read_file(rollback_player), "rollback-player");
    EXPECT_FALSE(path_exists(bundle_dir / "players/faramir.20.1.42.1000.1"));
    EXPECT_EQ(read_file(bundle_dir / "players/faramir.20.1.42.1000.0"), "live-player");
    EXPECT_EQ(read_file(bundle_dir / "plrobjs/faramir.obj"), "stuck-obj");
    EXPECT_EQ(read_file(dup_obj), "dup-obj");
}

TEST(LegacyCharacterArchive, RefusesSymlinksInArchiveSourcesBundlesAndLiveBuckets)
{
    ScopedTempDir temp;
    const fs::path root = temp.path();
    const fs::path real_target = root / "target.txt";
    write_file(real_target, "target");

    std::error_code sym_error;
    const fs::path sym_player = root / "players/A-E/sam";
    const fs::path sym_parent = sym_player.parent_path();
    fs::create_directories(sym_parent, sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    fs::create_symlink(real_target, sym_player, sym_error);
    if (sym_error) {
        GTEST_SKIP() << "Host filesystem denied symlink creation: " << sym_error.message();
    }

    // Symlinked source in archive_files() must fail and leave bundle empty/removed.
    const legacy_archive::ArchiveOutcome<legacy_archive::ReservedBundle> reserved_outcome
        = legacy_archive::reserve_bundle(root, "sam", 1000, 5);
    ASSERT_TRUE(reserved_outcome) << reserved_outcome.error()->message;
    legacy_archive::ReservedBundle reserved = *reserved_outcome.value();
    const fs::path bundle_dir = reserved.bundle_dir;
    const legacy_archive::ArchiveOutcome<legacy_archive::ArchivedBundle> archived
        = legacy_archive::archive_files(reserved, { sym_player, { }, { }, { } });
    ASSERT_FALSE(archived);
    EXPECT_EQ(archived.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    EXPECT_NE(archived.error()->message.find("source is not a regular file"), std::string::npos)
        << archived.error()->message;
    EXPECT_FALSE(path_exists(bundle_dir));

    // Symlinked source in backup_replaced_account_files() must fail without creating backup dir.
    const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> backup_result
        = legacy_archive::backup_replaced_account_files(root, "sam", 1000, 5, { sym_player });
    ASSERT_FALSE(backup_result);
    EXPECT_EQ(backup_result.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);

    // Symlinked entry inside a bundle must fail both list_bundles and restore_bundle.
    const fs::path sam_archive = legacy_archive::character_archive_directory(root, "sam");
    const fs::path poisoned_bundle = sam_archive / "1000-5/players";
    fs::create_directories(poisoned_bundle, sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    fs::create_symlink(real_target, poisoned_bundle / "sam", sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(root, "sam");
    ASSERT_FALSE(listed);
    EXPECT_EQ(listed.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> poisoned_restore
        = legacy_archive::restore_bundle(root, "sam", "1000-5");
    ASSERT_FALSE(poisoned_restore);
    EXPECT_EQ(poisoned_restore.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);

    // Symlinked live bucket directory must fail restore_bundle upfront before writing.
    const fs::path merry_archive = legacy_archive::character_archive_directory(root, "merry");
    write_file(merry_archive / "1000-6/players/merry", "merry-bytes");
    const fs::path real_bucket = root / "real-bucket";
    fs::create_directories(real_bucket, sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    const fs::path plrobjs_dir = root / "plrobjs";
    fs::create_directories(plrobjs_dir, sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    fs::create_directory_symlink(real_bucket, plrobjs_dir / "K-O", sym_error);
    ASSERT_FALSE(sym_error) << sym_error.message();
    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> live_symlink_restore
        = legacy_archive::restore_bundle(root, "merry", "1000-6");
    ASSERT_FALSE(live_symlink_restore);
    EXPECT_EQ(live_symlink_restore.error()->code, legacy_archive::ArchiveError::UNSAFE_PATH);
    EXPECT_FALSE(path_exists(root / "players/K-O/merry"));
}

} // namespace
