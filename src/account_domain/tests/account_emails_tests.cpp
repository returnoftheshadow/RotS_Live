#include "rots/account_domain/account_emails.h"

#include <gtest/gtest.h>

namespace {
using namespace rots::account_domain;

TEST(AccountDomainEmails, TheVerificationMailNamesTheAddressAndTheCode)
{
    const AccountEmail email = verification_email("player@example.com", "012345");
    EXPECT_EQ(email.subject, "RotS account verification code");
    EXPECT_EQ(email.body,
        "A verification code was requested for your RotS account.\n"
        "\n"
        "Email: player@example.com\n"
        "Verification code: 012345\n"
        "This code is valid for 15 minutes.\n"
        "\n"
        "If you did not request this code, you can ignore this email.");
}

TEST(AccountDomainEmails, TheResetMailSaysThePasswordHasNotChanged)
{
    const AccountEmail email = password_reset_email("player@example.com", "012345");
    EXPECT_EQ(email.subject, "RotS account password reset code");
    EXPECT_EQ(email.body,
        "A password reset was requested for your RotS account.\n"
        "\n"
        "Email: player@example.com\n"
        "Password reset code: 012345\n"
        "This code is valid for 15 minutes.\n"
        "\n"
        "If you did not request this reset, you can ignore this email. Your password has\n"
        "not been changed.");
}
} // namespace
