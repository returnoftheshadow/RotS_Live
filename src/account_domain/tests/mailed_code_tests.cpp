#include "rots/account_domain/mailed_code.h"

#include <gtest/gtest.h>

namespace {
using namespace rots::account_domain;

TEST(AccountDomainCode, ACodeIsGoodThroughItsFifteenthMinute)
{
    EXPECT_EQ(code_expiry(1000), 1900);
    EXPECT_FALSE(code_expired(1900, 1899));
    EXPECT_FALSE(code_expired(1900, 1900));
    EXPECT_TRUE(code_expired(1900, 1901));
}

TEST(AccountDomainCode, AnotherCodeMayBeSentAfterAFullMinute)
{
    EXPECT_EQ(seconds_until_resend(0, 5), 0) << "no code was ever sent";
    EXPECT_EQ(seconds_until_resend(1000, 1000), 60);
    EXPECT_EQ(seconds_until_resend(1000, 1059), 1);
    EXPECT_EQ(seconds_until_resend(1000, 1060), 0);
    EXPECT_EQ(seconds_until_resend(1000, 990), 70) << "the clock went back";
}

TEST(AccountDomainCode, ACodeIsPendingOnlyWithBothAHashAndADeadline)
{
    EXPECT_TRUE(code_pending("hash", 1900));
    EXPECT_FALSE(code_pending("", 1900));
    EXPECT_FALSE(code_pending("hash", 0));
}

TEST(AccountDomainCode, TheFifthWrongAnswerExhaustsACode)
{
    EXPECT_FALSE(code_exhausted(4));
    EXPECT_TRUE(code_exhausted(5));
    EXPECT_TRUE(code_exhausted(6));
}

TEST(AccountDomainCode, TrimmingRemovesOnlySurroundingWhitespace)
{
    EXPECT_EQ(trim_code("\t 123 456\r\n"), "123 456");
    EXPECT_EQ(trim_code("ABC"), "ABC");
    EXPECT_EQ(trim_code(" \v\f"), "");
    EXPECT_EQ(trim_code(""), "");
}

TEST(AccountDomainCode, TimesPastTheThirtyTwoBitLimitStayExact)
{
    constexpr std::int64_t AFTER_2038 = 5'000'000'000;
    EXPECT_EQ(code_expiry(AFTER_2038), 5'000'000'900);
    EXPECT_EQ(seconds_until_resend(AFTER_2038, AFTER_2038 + 59), 1);
}
} // namespace
