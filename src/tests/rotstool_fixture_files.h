#ifndef ROTS_TESTS_ROTSTOOL_FIXTURE_FILES_H
#define ROTS_TESTS_ROTSTOOL_FIXTURE_FILES_H

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace rots_tests {

// Fail on an unreadable file so two failed snapshots can never count as a match.
inline std::string contents_of(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        ADD_FAILURE() << "Could not read " << path;
        return "(unreadable)";
    }
    std::string contents;
    char buffer[4096];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0) {
        contents.append(buffer, static_cast<std::size_t>(file.gcount()));
    }
    EXPECT_TRUE(file.eof() && !file.bad()) << "Incomplete read of " << path;
    return contents;
}

// Directories have no bytes. An empty file still has a value.
using FixtureFiles = std::map<std::string, std::optional<std::string>>;

// Return only relative names so a failed comparison never prints account contents.
inline std::set<std::string> changed_paths(const FixtureFiles& before, const FixtureFiles& after)
{
    std::set<std::string> changes;
    for (const auto& [path, contents] : before) {
        const auto current = after.find(path);
        if (current == after.end() || current->second != contents) {
            changes.insert(path);
        }
    }

    for (const std::pair<const std::string, std::optional<std::string>>& entry : after) {
        if (before.count(entry.first) == 0) {
            changes.insert(entry.first);
        }
    }
    return changes;
}

// Capture each relative path under root and fail the test on an incomplete listing.
inline FixtureFiles files_under(const std::filesystem::path& root)
{
    FixtureFiles contents_by_path;
    std::error_code error;
    std::filesystem::recursive_directory_iterator entry(root, error);
    const std::filesystem::recursive_directory_iterator end;
    while (!error && entry != end) {
        const std::filesystem::path relative = entry->path().lexically_relative(root);
        std::string relative_path = relative.generic_string();
        std::error_code type_error;
        std::optional<std::string> contents;
        const std::filesystem::file_status status = entry->symlink_status(type_error);
        if (type_error) {
            ADD_FAILURE() << relative_path << ": " << type_error.message();
            return { };
        }

        if (std::filesystem::is_regular_file(status)) {
            contents = contents_of(entry->path());
        } else if (!std::filesystem::is_directory(status)) {
            ADD_FAILURE() << "Unexpected fixture entry: " << relative_path;
            return { };
        }
        contents_by_path.try_emplace(std::move(relative_path), std::move(contents));
        entry.increment(error);
    }

    if (error) {
        ADD_FAILURE() << root << ": " << error.message();
    }
    return contents_by_path;
}

} // namespace rots_tests

#endif // ROTS_TESTS_ROTSTOOL_FIXTURE_FILES_H
