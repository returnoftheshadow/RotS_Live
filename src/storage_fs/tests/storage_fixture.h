#ifndef ROTS_STORAGE_FS_TESTS_STORAGE_FIXTURE_H
#define ROTS_STORAGE_FS_TESTS_STORAGE_FIXTURE_H
#include "rots/storage_fs/atomic_file_store.h"
#include <chrono>
#include <fstream>
#include <gtest/gtest.h>

namespace rots::storage_fs::testing_support {
namespace disk = std::filesystem;

// Creates missing parent directories and may replace an existing file.
inline constexpr WriteOptions WITH_PARENTS { FileAccess::PRIVATE, true, false };
// Creates missing parent directories and refuses to replace an existing file.
inline constexpr WriteOptions NEW_WITH_PARENTS { FileAccess::PRIVATE, true, true };

// Gives each test its own scratch directory, removed afterwards, and records every diagnostic the
// code under test logs.
class ScratchTree : public testing::Test, public rots::diagnostic_log::DiagnosticLogger {
protected:
    void SetUp() override
    {
        std::error_code error;
        const disk::path system_temp = disk::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        const disk::path temporary = disk::canonical(system_temp, error);
        ASSERT_FALSE(error) << error.message();
        const std::chrono::steady_clock::rep stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 100; ++attempt) {
            const disk::path candidate = temporary
                / ("rots-store-" + std::to_string(stamp) + "-" + std::to_string(attempt));
            if (disk::create_directory(candidate, error)) {
                root = candidate;
                return;
            }
            ASSERT_FALSE(error) << error.message();
        }
        FAIL() << "Unable to reserve temporary root";
    }

    void TearDown() override
    {
        if (!root.empty()) {
            std::error_code error;
            disk::remove_all(root, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void log(rots::diagnostic_log::Severity, std::string_view message) noexcept override
    {
        diagnostic.append(message);
    }

    // Returns the file's raw bytes, read without the store under test. A file that cannot be opened
    // fails the test and reads as empty.
    std::string bytes(const disk::path& relative) const
    {
        std::ifstream input(root / relative, std::ios::binary);
        EXPECT_TRUE(input) << relative;
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    // True when a file or directory of this name exists under root. A filesystem error fails the
    // test.
    bool present(const disk::path& relative) const
    {
        std::error_code error;
        const bool found = disk::exists(root / relative, error);
        EXPECT_FALSE(error) << error.message();
        return found;
    }

    disk::path root; // Reserved by SetUp. Empty when that failed, so TearDown removes nothing.
    // Messages logged since the test began or last cleared this, joined without separators.
    std::string diagnostic;
};

} // namespace rots::storage_fs::testing_support

#endif
