#include "rots/outcome/outcome.h"
#include <gtest/gtest.h>
#include <memory>

using namespace rots::outcome;

TEST(Outcome, DistinguishesIdenticalValueAndErrorTypesWithoutThrowing)
{
    using Result = Outcome<int, int>;
    const Result value = Result::success(7);
    const Result error = Result::failure(7);
    ASSERT_TRUE(value);
    EXPECT_EQ(nullptr, value.error());
    EXPECT_EQ(7, *value.value());
    ASSERT_FALSE(error);
    EXPECT_EQ(nullptr, error.value());
    EXPECT_EQ(7, *error.error());
}

TEST(Outcome, TransfersOwnershipAndPropagatesDistinctFailureReasons)
{
    using Result = Outcome<std::unique_ptr<int>, ErrorCategory>;
    auto payload = std::make_unique<int>(42);
    const Result value = Result::success(std::move(payload));
    ASSERT_TRUE(value);
    EXPECT_EQ(42, **value.value());
    const ErrorCategory reasons[]
        = { ErrorCategory::REJECTED, ErrorCategory::IO, ErrorCategory::CONTRACT };
    for (const ErrorCategory reason : reasons) {
        const Result failure = Result::failure(reason);
        const ErrorCategory* failure_error = failure.error();
        ASSERT_NE(nullptr, failure_error);
        const Status status = Status::failure(*failure_error);
        ASSERT_FALSE(status);
        EXPECT_EQ(reason, *status.error());
    }
    const Status ok = Status::success({ });
    EXPECT_TRUE(ok);
}
