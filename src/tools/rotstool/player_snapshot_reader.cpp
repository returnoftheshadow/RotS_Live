#include "player_snapshot_reader.h"
#include <algorithm>
#include <cerrno>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

namespace rotstool {
namespace disk = std::filesystem;
using rots::storage_fs::SnapshotFile;
namespace {
    constexpr std::string_view ACCOUNTS = "accounts/";

    // True for a file the import reads. The rest are deleted characters, the legacy archive and
    // files outside the folders the game keeps characters in, which it only counts.
    bool needs_bytes(std::string_view key)
    {
        if (key.compare(0, ACCOUNTS.size(), ACCOUNTS) == 0) {
            return true;
        }
        const auto folder = key.find('/');
        const auto file = key.find('/', folder + 1);
        const auto bucket = key.substr(folder + 1, file - folder - 1);
        return file != key.npos && bucket != "ZZZ" && key.substr(0, folder) != "legacy_archive"
            && key.find('/', file + 1) == key.npos;
    }
} // namespace

PlayerSnapshotReader::PlayerSnapshotReader(disk::path root)
    : snapshot_root(std::move(root))
{
}

bool PlayerSnapshotReader::fail(std::string_view reason, const disk::path& file, int system)
{
    failure = { reason, file, system };
    return false;
}

bool PlayerSnapshotReader::list(std::vector<SnapshotFile>& out_files)
{
    std::error_code error;
    const auto root = disk::symlink_status(snapshot_root, error);
    if (!disk::is_directory(root)) {
        return fail("SNAPSHOT_NOT_A_DIRECTORY", { }, error.value());
    }

    for (const std::string folder :
        { "accounts", "players", "plrobjs", "exploits", "legacy_archive" }) {
        const auto top = snapshot_root / folder;
        const auto status = disk::symlink_status(top, error);
        if (status.type() == disk::file_type::not_found) {
            if (folder == "players") {
                return fail("REQUIRED_SOURCE_DIRECTORY_MISSING", folder);
            }
            continue; // Older copies have no accounts, and most no archive.
        }

        if (!disk::is_directory(status)) {
            return fail("NOT_A_DIRECTORY", folder, error.value());
        }

        disk::recursive_directory_iterator entry(top, error);
        for (; !error && entry != disk::recursive_directory_iterator(); entry.increment(error)) {
            const auto relative = entry->path().lexically_relative(snapshot_root);
            const auto type = entry->symlink_status(error).type();
            if (error) {
                return fail("UNREADABLE_ENTRY", relative, error.value());
            }

            if (type == disk::file_type::directory) {
                continue;
            }

            if (type != disk::file_type::regular) {
                return fail("LINK_OR_SPECIAL_FILE", relative);
            }

            if (out_files.size() == MAX_FILES) {
                return fail("TOO_MANY_FILES", relative);
            }
            out_files.push_back({ relative.generic_string(), { } });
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
    if (!needs_bytes(in_out_file.key)) {
        return true;
    }

    std::error_code error;
    const auto path = snapshot_root / in_out_file.key;
    const auto size = disk::file_size(path, error);
    if (error) {
        return fail("UNREADABLE_FILE", in_out_file.key, error.value());
    }

    if (size > MAX_FILE_BYTES) {
        return fail("FILE_TOO_LARGE", in_out_file.key);
    }
    in_out_total += static_cast<std::size_t>(size);
    if (in_out_total > MAX_TOTAL_BYTES) {
        return fail("SNAPSHOT_TOO_LARGE", in_out_file.key);
    }

    errno = 0;
    std::ifstream input(path, std::ios::binary);
    in_out_file.bytes.assign(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    if (!input || in_out_file.bytes.size() != size) {
        return fail("UNREADABLE_FILE", in_out_file.key, errno);
    }
    return true;
}

bool PlayerSnapshotReader::read(std::vector<SnapshotFile>& out_files)
{
    failure = { };
    out_files.clear();
    if (!list(out_files)) {
        return false;
    }

    std::size_t total = 0;
    for (auto& file : out_files) {
        if (!load(file, total)) {
            return false;
        }
    }
    return true;
}

bool PlayerSnapshotReader::still_holds(const std::vector<SnapshotFile>& files)
{
    failure = { };
    std::vector<SnapshotFile> current;
    if (!list(current)) {
        return false;
    }

    if (current.size() != files.size()) {
        return fail("SNAPSHOT_CHANGED");
    }

    std::size_t total = 0;
    for (std::size_t index = 0; index < files.size(); ++index) {
        auto& file = current[index];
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
