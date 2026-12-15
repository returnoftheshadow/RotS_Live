#ifndef ROTS_TESTS_WORLD_FIXTURE_H
#define ROTS_TESTS_WORLD_FIXTURE_H

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace rots_tests {

// The fixture tree is independent of the process working directory and the integration world.
inline std::filesystem::path world_fixture(const char* relative_path)
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path()
        / "tests/fixtures/persistence/world" / relative_path;
}

// Legacy loaders mutate global tables and can exit successfully on malformed input.
// Reserve a distinct exit code for reaching the end of all fixture assertions.
inline void expect_world_fixture(void (*check)())
{
    constexpr int completed = 42;
    EXPECT_EXIT(
        {
            check();
            if (::testing::Test::HasFailure()) {
                // GoogleTest suppresses normal assertion output in a death test child.
                const auto* result = ::testing::UnitTest::GetInstance()->current_test_info()->result();
                for (int index = 0; index < result->total_part_count(); ++index) {
                    const auto& part = result->GetTestPartResult(index);
                    if (part.failed()) {
                        std::fprintf(stderr, "%s:%d %s\n", part.file_name(), part.line_number(), part.message());
                    }
                }
                std::_Exit(EXIT_FAILURE);
            }
            std::_Exit(completed);
        },
        ::testing::ExitedWithCode(completed), "");
}

} // namespace rots_tests

#endif
