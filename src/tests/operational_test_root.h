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
        std::error_code error;
        const std::filesystem::path parent = std::filesystem::temp_directory_path(error);
        if (error) {
            return testing::AssertionFailure() << error.message();
        }
        std::random_device random;
        const std::random_device::result_type suffix = random();
        return enter_under(parent, suffix);
    }

    // Try distinct names under parent even when concurrent tests draw the same suffix.
    [[nodiscard]] testing::AssertionResult enter_under(const std::filesystem::path& parent, unsigned suffix)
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
        const std::filesystem::path absolute_parent = disk::absolute(parent, error);
        if (error) {
            return testing::AssertionFailure() << error.message();
        }
        const std::string prefix = "rots-operational-" + std::to_string(suffix) + "-";
        constexpr unsigned MAX_ATTEMPTS = 32;
        for (unsigned attempt = 0; attempt < MAX_ATTEMPTS; ++attempt) {
            const std::filesystem::path candidate = absolute_parent / (prefix + std::to_string(attempt));
            if (disk::create_directory(candidate, error)) {
                owned = candidate;
                break;
            }

            if (error && error != std::errc::file_exists) {
                return testing::AssertionFailure() << "Cannot reserve " << candidate << ": " << error.message();
            }
        }

        if (owned.empty()) {
            return testing::AssertionFailure() << "Cannot reserve " << prefix << " under " << absolute_parent
                                               << ": each of " << MAX_ATTEMPTS << " candidates already exists";
        }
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
