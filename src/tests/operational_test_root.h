#ifndef ROTS_TESTS_OPERATIONAL_TEST_ROOT_H
#define ROTS_TESTS_OPERATIONAL_TEST_ROOT_H

#include <gtest/gtest.h>

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

// Isolate legacy relative paths in a private tree. Only one test may change cwd per process.
class OperationalTestRoot {
public:
    OperationalTestRoot() = default;
    OperationalTestRoot(const OperationalTestRoot&) = delete;
    OperationalTestRoot& operator=(const OperationalTestRoot&) = delete;

    // Enter once. Callers must assert success before invoking any legacy file operation.
    [[nodiscard]] testing::AssertionResult enter()
    {
        namespace disk = std::filesystem;
        std::error_code error;
        if (!owned.empty()) {
            return testing::AssertionFailure() << "Test tree already allocated";
        }
        previous = disk::current_path(error);
        if (error) {
            return testing::AssertionFailure() << error.message();
        }
        const auto parent = disk::temp_directory_path(error);
        if (error) {
            return testing::AssertionFailure() << error.message();
        }
        std::random_device random;
        const auto suffix = random();
        const auto folder = parent / ("rots-operational-" + std::to_string(suffix));
        const auto candidate = disk::absolute(folder, error);
        if (error || !disk::create_directory(candidate, error)) {
            return testing::AssertionFailure() << "Cannot reserve " << folder << ": " << error.message();
        }
        owned = candidate;
        // Legacy board files contain process addresses. Restrict access before writing any data.
        disk::permissions(owned, disk::perms::owner_all, disk::perm_options::replace, error);
        if (error) {
            return testing::AssertionFailure() << "Cannot secure test tree: " << error.message();
        }

        if (!disk::create_directory(owned / "boards", error)
            || !disk::create_directory(owned / "misc", error)) {
            return testing::AssertionFailure() << error.message();
        }
        disk::current_path(owned, error);
        if (error) {
            return testing::AssertionFailure() << error.message();
        }
        return testing::AssertionSuccess();
    }

    // Restore the process directory before deleting anything, even after an assertion fails.
    ~OperationalTestRoot()
    {
        if (owned.empty()) {
            return;
        }
        std::error_code error;
        std::filesystem::current_path(previous, error);
        if (error) {
            ADD_FAILURE() << "Cannot restore test directory: " << error.message();
            return;
        }
        std::filesystem::remove_all(owned, error);
        EXPECT_FALSE(error) << "Cannot remove test tree: " << error.message();
    }

private:
    std::filesystem::path previous; // Directory to restore after the case.
    std::filesystem::path owned; // Set only after exclusive creation succeeds.
};

#endif
