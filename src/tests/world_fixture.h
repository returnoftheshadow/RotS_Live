#ifndef ROTS_TESTS_WORLD_FIXTURE_H
#define ROTS_TESTS_WORLD_FIXTURE_H

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace rots_tests {

// The path of relative_path inside the checked-in fixture world. It is built from this header's
// location, not the current directory.
inline std::filesystem::path world_fixture(const char* relative_path)
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path()
        / "tests/fixtures/persistence/world" / relative_path;
}

// Runs check in a child process, and passes only when check returns with no failed assertion.
// The distinct exit code matters because a legacy loader can exit with success on bad input.
inline void expect_world_fixture(void (*check)())
{
    constexpr int completed = 42;
    EXPECT_EXIT(
        {
            check();
            if (::testing::Test::HasFailure()) {
                // GoogleTest suppresses normal assertion output in a death test child.
                const testing::TestInfo* test = ::testing::UnitTest::GetInstance()->current_test_info();
                const testing::TestResult* result = test->result();
                for (int index = 0; index < result->total_part_count(); ++index) {
                    const testing::TestPartResult& part = result->GetTestPartResult(index);
                    if (part.failed()) {
                        std::fprintf(stderr, "%s:%d %s\n", part.file_name(),
                            part.line_number(), part.message());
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
