#pragma once
#include "rots/storage_fs/atomic_file_store.h"
#include <chrono>
#include <fstream>
#include <gtest/gtest.h>

namespace rots::storage_fs::testing_support {
namespace disk = std::filesystem;
// Own only the directory successfully reserved by this test.
class ScratchTree : public testing::Test, public rots::diagnostic_log::DiagnosticLogger {
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto system_temp = disk::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        const auto temporary = disk::canonical(system_temp, error);
        ASSERT_FALSE(error) << error.message();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto candidate = temporary / ("rots-store-" + std::to_string(stamp) + "-" + std::to_string(attempt));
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

    // Read independently of the production read path.
    std::string bytes(const disk::path& relative) const
    {
        std::ifstream input(root / relative, std::ios::binary);
        EXPECT_TRUE(input) << relative;
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    bool present(const disk::path& relative) const
    {
        std::error_code error;
        const bool found = disk::exists(root / relative, error);
        EXPECT_FALSE(error) << error.message();
        return found;
    }

    disk::path root; // Unique scratch tree.
    std::string diagnostic; // Every diagnostic emitted during a test.
};

} // namespace rots::storage_fs::testing_support
