#include "player_snapshot_reader.h"
#include "rots/storage_fs/player_import_plan.h"
#include <algorithm>
#include <cerrno>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace rotstool {
namespace disk = std::filesystem;
using rots::storage_fs::SnapshotFile;
PlayerSnapshotReader::PlayerSnapshotReader(disk::path root, std::set<std::string> absent)
    : snapshot_root(std::move(root))
    , absent_folders(std::move(absent))
{
}

bool PlayerSnapshotReader::fail(std::string_view reason, const disk::path& file, int system)
{
    failure = { reason, file, system };
    return false;
}

bool PlayerSnapshotReader::list(std::vector<SnapshotFile>& out_files)
{
    out_files.clear();
    std::error_code error;
    const disk::file_status root = disk::symlink_status(snapshot_root, error);
    if (!disk::is_directory(root)) {
        return fail("SNAPSHOT_NOT_A_DIRECTORY", { }, error.value());
    }

    for (const std::string folder :
        { "accounts", "players", "plrobjs", "exploits", "legacy_archive" }) {
        const disk::path top = snapshot_root / folder;
        const disk::file_status status = disk::symlink_status(top, error);
        if (status.type() == disk::file_type::none) {
            return fail("UNREADABLE_ENTRY", folder, error.value());
        }

        const bool confirmed_absent = absent_folders.count(folder) != 0;
        if (status.type() == disk::file_type::not_found) {
            // Without accounts, owned characters would look unowned. Without the other two,
            // characters would lose their belongings or history unseen.
            if (!confirmed_absent && folder != "legacy_archive") {
                return fail("REQUIRED_SOURCE_DIRECTORY_MISSING", folder);
            }
            continue;
        }

        if (confirmed_absent) {
            return fail("CONFIRMED_ABSENT_DIRECTORY_EXISTS", folder);
        }

        if (!disk::is_directory(status)) {
            return fail("NOT_A_DIRECTORY", folder, error.value());
        }

        disk::recursive_directory_iterator entry(top, error);
        for (; !error && entry != disk::recursive_directory_iterator(); entry.increment(error)) {
            const disk::path relative = entry->path().lexically_relative(snapshot_root);
            const disk::file_type type = entry->symlink_status(error).type();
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
    failure = { };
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
