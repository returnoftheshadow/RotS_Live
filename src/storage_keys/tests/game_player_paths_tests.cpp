#include "rots/storage_keys/game_player_paths.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace {
using namespace rots::storage_keys;

TEST(GamePlayerPaths, FormatsFiledAccountAndUnclaimedPaths)
{
    EXPECT_EQ(filed_path("players", "aragorn", ""), "players/A-E/aragorn");
    EXPECT_EQ(filed_path("players", "zed", ".20.1.5.1700000000.0"), "players/U-Z/zed.20.1.5.1700000000.0");
    EXPECT_EQ(filed_path("players", "9lives", ""), "players/ZZZ/9lives");
    EXPECT_EQ(game_account_folder("tester@example.com"), "accounts/P-T/tester@example.com/");
    EXPECT_EQ(game_account_folder("9x@example.com"), "accounts/ZZZ/9x@example.com/");
    EXPECT_EQ(unclaimed_file("frodo", ".claim.json"), "unclaimed/F-J/frodo.claim.json");
}

TEST(GamePlayerPaths, AcceptsOnlyPlainNestedSubfoldersEndingInExpectedFile)
{
    constexpr std::string_view EXPECTED_FILE = "bob.objects.json";
    const std::array<std::string_view, 3> accepted_paths {
        "bob.objects.json",
        "old/bob.objects.json",
        "a/b/bob.objects.json"
    };
    for (const std::string_view path : accepted_paths) {
        EXPECT_TRUE(owned_asset_path(path, EXPECTED_FILE)) << path;
    }

    const std::array<std::string_view, 13> rejected_paths {
        "",
        "amy.objects.json",
        "/bob.objects.json",
        "../bob.objects.json",
        "./bob.objects.json",
        "old/../bob.objects.json",
        "old/./bob.objects.json",
        "old//bob.objects.json",
        "C:/bob.objects.json",
        "c:/bob.objects.json",
        "old\\x/bob.objects.json",
        "old\\bob.objects.json",
        "bob.objects.json/"
    };
    for (const std::string_view path : rejected_paths) {
        EXPECT_FALSE(owned_asset_path(path, EXPECTED_FILE)) << path;
    }

    EXPECT_FALSE(owned_asset_path("old/xbob.objects.json", EXPECTED_FILE));
}

} // namespace
