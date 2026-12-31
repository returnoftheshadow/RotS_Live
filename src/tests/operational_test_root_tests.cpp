#include "operational_test_root.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace disk = std::filesystem;

TEST(OperationalRoot, SkipsOccupiedNamesAndRemovesOnlyTheDirectoryItReserved)
{
    OperationalTestRoot outer;
    ASSERT_TRUE(outer.enter());
    std::error_code error;
    const disk::path parent = disk::current_path(error);
    ASSERT_FALSE(error) << error.message();
    constexpr unsigned SUFFIX = 42;
    const disk::path occupied = parent / "rots-operational-42-0";
    ASSERT_TRUE(disk::create_directory(occupied, error)) << error.message();
    const disk::path marker = occupied / "keep";
    ASSERT_TRUE(disk::create_directory(marker, error)) << error.message();

    const disk::path occupied_file = parent / "rots-operational-42-1";
    constexpr char CONTENTS[] = "keep this file";
    std::ofstream output(occupied_file, std::ios::binary);
    output << CONTENTS;
    output.close();
    ASSERT_TRUE(output);

    disk::path reserved;
    {
        OperationalTestRoot inner;
        ASSERT_TRUE(inner.enter_under(parent, SUFFIX));
        reserved = disk::current_path(error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NE(reserved, occupied);
        ASSERT_NE(reserved, occupied_file);
        EXPECT_TRUE(disk::is_directory("boards", error)) << error.message();
        EXPECT_TRUE(disk::is_directory("misc", error)) << error.message();
    }
    EXPECT_EQ(disk::current_path(error), parent);
    EXPECT_FALSE(error) << error.message();
    EXPECT_FALSE(disk::exists(reserved, error));
    EXPECT_FALSE(error) << error.message();
    std::ifstream input(occupied_file, std::ios::binary);
    ASSERT_TRUE(input);
    const std::string bytes(std::istreambuf_iterator<char> { input }, { });
    EXPECT_EQ(bytes, CONTENTS);
    EXPECT_TRUE(disk::is_directory(marker, error)) << error.message();
    EXPECT_FALSE(disk::exists(occupied / "boards", error));
    EXPECT_FALSE(error) << error.message();
    EXPECT_FALSE(disk::exists(occupied / "misc", error));
    EXPECT_FALSE(error) << error.message();
}

TEST(OperationalRoot, ReportsExhaustedNamesWithoutEnteringOrRemovingAnotherTree)
{
    OperationalTestRoot outer;
    ASSERT_TRUE(outer.enter());
    std::error_code error;
    const disk::path parent = disk::current_path(error);
    ASSERT_FALSE(error) << error.message();
    constexpr unsigned SUFFIX = 17;
    constexpr unsigned OCCUPIED_COUNT = 32;
    for (unsigned attempt = 0; attempt < OCCUPIED_COUNT; ++attempt) {
        const disk::path occupied = parent / ("rots-operational-17-" + std::to_string(attempt));
        ASSERT_TRUE(disk::create_directory(occupied, error)) << error.message();
    }

    {
        OperationalTestRoot inner;
        const testing::AssertionResult result = inner.enter_under(parent, SUFFIX);
        ASSERT_FALSE(result);
        const std::string_view reason = result.message();
        EXPECT_NE(reason.find("already exists"), std::string_view::npos) << reason;
    }
    EXPECT_EQ(disk::current_path(error), parent);
    EXPECT_FALSE(error) << error.message();
    for (unsigned attempt = 0; attempt < OCCUPIED_COUNT; ++attempt) {
        const disk::path occupied = parent / ("rots-operational-17-" + std::to_string(attempt));
        EXPECT_TRUE(disk::is_empty(occupied, error)) << occupied << error.message();
    }
}

} // namespace
