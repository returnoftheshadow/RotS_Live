#include "player_snapshot_reader.h"
#include "rots/storage_fs/player_import_plan.h"
#include "rots/storage_keys/player_paths.h"
#include <algorithm>
#include <cerrno>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace rotstool {
namespace disk = std::filesystem;
using rots::storage_fs::SnapshotFile;
namespace {
    // The only folder a copy may lack without a word: a game that never converted has none.
    constexpr std::string_view ARCHIVE_FOLDER = "legacy_archive";

    // Returns the letter folders of folder that the import reads. OTHER_FOLDER holds only deleted
    // characters, except below accounts/, where it holds accounts like the others.
    std::vector<std::string> letter_folders(std::string_view folder)
    {
        std::vector<std::string> result;
        if (folder == ARCHIVE_FOLDER) {
            return result;
        }

        for (const std::string_view letters : rots::storage_keys::PLAYER_FOLDERS) {
            if (letters != rots::storage_keys::OTHER_FOLDER || folder == "accounts") {
                result.push_back(std::string(folder) + "/" + std::string(letters));
            }
        }
        return result;
    }
} // namespace

bool PlayerSnapshotReader::may_be_absent(std::string_view folder)
{
    for (const std::string_view top : { "accounts", "plrobjs", "exploits" }) {
        const std::vector<std::string> letters = letter_folders(top);
        if (folder == top || std::find(letters.begin(), letters.end(), folder) != letters.end()) {
            return true;
        }
    }
    return false;
}

PlayerSnapshotReader::PlayerSnapshotReader(disk::path root, std::set<std::string> absent)
    : snapshot_root(std::move(root))
    , absent_folders(std::move(absent))
{
}

bool PlayerSnapshotReader::fail(std::string_view reason, const disk::path& file, int system)
{
    failures.push_back({ reason, file, system });
    return false;
}

bool PlayerSnapshotReader::check_folder(const std::string& folder)
{
    std::error_code error;
    const disk::file_status status = disk::symlink_status(snapshot_root / folder, error);
    if (status.type() == disk::file_type::none) {
        return fail("UNREADABLE_ENTRY", folder, error.value());
    }

    const bool confirmed_absent = absent_folders.count(folder) != 0;
    if (status.type() == disk::file_type::not_found) {
        // Without an accounts folder, owned characters would look unowned. Without the others,
        // characters would vanish or lose their belongings or history unseen.
        if (!confirmed_absent && folder != ARCHIVE_FOLDER) {
            fail("REQUIRED_SOURCE_DIRECTORY_MISSING", folder);
        }
        return false;
    }

    if (confirmed_absent) {
        return fail("CONFIRMED_ABSENT_DIRECTORY_EXISTS", folder);
    }

    if (!disk::is_directory(status)) {
        return fail("NOT_A_DIRECTORY", folder, error.value());
    }
    return true;
}

bool PlayerSnapshotReader::list(std::vector<SnapshotFile>& out_files)
{
    out_files.clear();
    std::error_code error;
    const disk::file_status root = disk::symlink_status(snapshot_root, error);
    if (!disk::is_directory(root)) {
        return fail("SNAPSHOT_NOT_A_DIRECTORY", { }, error.value());
    }

    std::vector<std::string> folders;
    for (const std::string folder :
        { "accounts", "players", "plrobjs", "exploits", "legacy_archive" }) {
        if (!check_folder(folder)) {
            continue;
        }

        folders.push_back(folder);
        for (const std::string& letters : letter_folders(folder)) {
            check_folder(letters);
        }
    }

    if (!failures.empty()) {
        return false;
    }

    for (const std::string& folder : folders) {
        const disk::path top = snapshot_root / folder;
        disk::recursive_directory_iterator entry(top, error);
        for (; !error && entry != disk::recursive_directory_iterator(); entry.increment(error)) {
            const disk::path relative = entry->path().lexically_relative(snapshot_root);
            const disk::file_type type = entry->symlink_status(error).type();
            if (error) {
                return fail("UNREADABLE_ENTRY", relative, error.value());
            }

            std::string key = relative.generic_string();
            if (type == disk::file_type::directory) {
                const bool empty = disk::is_empty(entry->path(), error);
                if (error) {
                    return fail("UNREADABLE_DIRECTORY", relative, error.value());
                }

                if (!empty) {
                    continue;
                }
                key += '/';
            } else if (type != disk::file_type::regular) {
                return fail("LINK_OR_SPECIAL_FILE", relative);
            }

            if (out_files.size() == MAX_FILES) {
                return fail("TOO_MANY_FILES", relative);
            }
            out_files.push_back({ std::move(key), { } });
        }

        if (error) {
            return fail("UNREADABLE_DIRECTORY", folder, error.value());
        }
    }

    const auto earlier = [](const SnapshotFile& left, const SnapshotFile& right) -> bool {
        return left.key < right.key;
    };
    std::sort(out_files.begin(), out_files.end(), earlier);
    return true;
}

bool PlayerSnapshotReader::load(SnapshotFile& in_out_file, std::size_t& in_out_total)
{
    if (!rots::storage_fs::import_reads(in_out_file.key)) {
        return true;
    }

    // Look again right before opening, in case a link took the listed file's place.
    std::error_code error;
    const disk::path path = snapshot_root / in_out_file.key;
    const disk::file_status status = disk::symlink_status(path, error);
    if (error || !disk::is_regular_file(status)) {
        return fail("UNREADABLE_FILE", in_out_file.key, error.value());
    }

    const std::uintmax_t size = disk::file_size(path, error);
    if (error) {
        return fail("UNREADABLE_FILE", in_out_file.key, error.value());
    }

    if (size > MAX_FILE_BYTES) {
        return fail("FILE_TOO_LARGE", in_out_file.key);
    }

    const auto expected = static_cast<std::size_t>(size);
    in_out_total += expected;
    if (in_out_total > MAX_TOTAL_BYTES) {
        return fail("SNAPSHOT_TOO_LARGE", in_out_file.key);
    }

    // Ask for one byte more than expected, so a growing file is noticed and never followed.
    errno = 0;
    std::ifstream input(path, std::ios::binary);
    in_out_file.bytes.resize(expected + 1);
    input.read(in_out_file.bytes.data(), static_cast<std::streamsize>(expected + 1));
    const auto count = static_cast<std::size_t>(input.gcount());
    in_out_file.bytes.resize(count);
    if (!input.eof() || count != expected) {
        return fail("UNREADABLE_FILE", in_out_file.key, errno);
    }
    return true;
}

bool PlayerSnapshotReader::read(std::vector<SnapshotFile>& out_files)
{
    failures.clear();
    if (!list(out_files)) {
        return false;
    }

    std::size_t total = 0;
    for (SnapshotFile& file : out_files) {
        if (!load(file, total)) {
            return false;
        }
    }
    return true;
}

bool PlayerSnapshotReader::still_holds(const std::vector<SnapshotFile>& files)
{
    failures.clear();
    std::vector<SnapshotFile> current;
    if (!list(current)) {
        return false;
    }

    if (current.size() != files.size()) {
        return fail("SNAPSHOT_CHANGED");
    }

    std::size_t total = 0;
    for (std::size_t index = 0; index < files.size(); ++index) {
        SnapshotFile& file = current[index];
        if (file.key != files[index].key) {
            return fail("SNAPSHOT_CHANGED", file.key);
        }

        if (!load(file, total)) {
            return false;
        }

        if (file.bytes != files[index].bytes) {
            return fail("SNAPSHOT_CHANGED", file.key);
        }
        file.bytes = { }; // Keep one file in memory at a time.
    }
    return true;
}

} // namespace rotstool
