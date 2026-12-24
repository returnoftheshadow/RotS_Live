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
    const Result value = Result::success(std::make_unique<int>(42));
    ASSERT_TRUE(value);
    EXPECT_EQ(42, **value.value());
    const ErrorCategory reasons[]
        = { ErrorCategory::REJECTED, ErrorCategory::IO, ErrorCategory::CONTRACT };
    for (const ErrorCategory reason : reasons) {
        const Result failure = Result::failure(reason);
        const Status status = Status::failure(*failure.error());
        ASSERT_FALSE(status);
        EXPECT_EQ(reason, *status.error());
    }
    EXPECT_TRUE(Status::success({ }));
}
