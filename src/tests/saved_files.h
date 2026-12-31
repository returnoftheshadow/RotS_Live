/* saved_files.h */

#ifndef ROTS_TESTS_SAVED_FILES_H
#define ROTS_TESTS_SAVED_FILES_H

#include "account_management.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

// What tests read from the files a save writes, and how they keep a save from writing one.
namespace rots_tests {

// The whole of the file at path; empty, after reporting why, when it cannot be read.
inline std::string read_saved_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file) << "Could not read " << path;
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// Whether the character file of name, on the account account_name under the working directory, says
// that gear had changed since the last gear save. A gear save clears that mark, so a file that
// carries it was written before the gear. The mark shows only here, because loading drops it.
inline bool was_saved_before_the_gear(const std::string& account_name, const std::string& name)
{
    // How a character file names PLR_CRASH.
    constexpr std::string_view GEAR_CHANGED_MARK = "\"crash\"";
    const std::string path = account::account_character_player_path(".", account_name, name);
    return read_saved_file(path).find(GEAR_CHANGED_MARK) != std::string::npos;
}

// The file a save writes before it renames it to path.
inline std::filesystem::path temporary_file_of(const std::string& path)
{
    return path + ".tmp";
}

// Puts a folder in the place of path's temporary file, so no save can replace path. The folder holds
// a file, because a save that failed would remove an empty one.
inline void block_saves_of(const std::string& path)
{
    const std::filesystem::path blocker = temporary_file_of(path);
    std::error_code error;
    ASSERT_TRUE(std::filesystem::create_directory(blocker, error)) << blocker << ": " << error.message();
    std::ofstream content(blocker / "in-the-way");
    content << "in the way";
    content.close();
    ASSERT_TRUE(content) << "Could not fill " << blocker;
}

// Lets saves replace path again.
inline void unblock_saves_of(const std::string& path)
{
    std::error_code error;
    std::filesystem::remove_all(temporary_file_of(path), error);
    ASSERT_FALSE(error) << error.message();
}

} // namespace rots_tests

#endif /* ROTS_TESTS_SAVED_FILES_H */
