#include "rots/storage_keys/player_paths.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace rots::storage_keys;

TEST(StorageKeysPlayerFolder, FollowsTheFirstLetterInEitherCase)
{
    const std::vector<std::pair<std::string, std::string_view>> ranges {
        { "abcde", "A-E" }, { "fghij", "F-J" }, { "klmno", "K-O" }, { "pqrst", "P-T" },
        { "uvwxyz", "U-Z" }
    };
    for (const std::pair<std::string, std::string_view>& range : ranges) {
        for (const char letter : range.first) {
            const std::string name = letter + std::string("Zz");
            EXPECT_EQ(player_folder(name), range.second) << name;
            const std::string capital = static_cast<char>(letter - 'a' + 'A') + std::string("zz");
            EXPECT_EQ(player_folder(capital), range.second) << capital;
        }
    }
}

TEST(StorageKeysPlayerFolder, FilesEveryOtherFirstByteUnderZzz)
{
    EXPECT_EQ(player_folder(""), OTHER_FOLDER);
    int others = 0;
    for (int byte = 0; byte < 256; ++byte) {
        const std::string name = static_cast<char>(byte) + std::string("bob");
        const bool letter = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
        const std::string_view folder = player_folder(name);
        EXPECT_EQ(folder != OTHER_FOLDER, letter) << byte;
        const auto found = std::find(PLAYER_FOLDERS.begin(), PLAYER_FOLDERS.end(), folder);
        EXPECT_NE(found, PLAYER_FOLDERS.end());
        if (folder == OTHER_FOLDER) {
            ++others;
        }
    }
    EXPECT_EQ(others, 256 - 2 * 26);
}

} // namespace
