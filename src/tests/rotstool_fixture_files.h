#ifndef ROTS_TESTS_ROTSTOOL_FIXTURE_FILES_H
#define ROTS_TESTS_ROTSTOOL_FIXTURE_FILES_H

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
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

// Returns every path under root, relative to it, mapped to the file's contents ("(directory)" for
// a directory). Fail the test on an incomplete listing.
inline std::map<std::string, std::string> files_under(const std::filesystem::path& root)
{
    std::map<std::string, std::string> contents_by_path;
    std::error_code error;
    std::filesystem::recursive_directory_iterator entry(root, error);
    const std::filesystem::recursive_directory_iterator end;
    while (!error && entry != end) {
        const auto relative = entry->path().lexically_relative(root);
        std::string relative_path = relative.generic_string();
        std::error_code type_error;
        std::string contents = "(directory)";
        const bool directory = entry->is_directory(type_error);
        if (type_error) {
            ADD_FAILURE() << relative_path << ": " << type_error.message();
            return { };
        }

        if (!directory) {
            contents = contents_of(entry->path());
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
