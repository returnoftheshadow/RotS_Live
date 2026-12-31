#include "rots/account_domain/email_redaction.h"

#include <gtest/gtest.h>

#include <string>

namespace {

using rots::account_domain::obfuscate_emails_in_text;

TEST(EmailRedaction, EmptyStringReturnsEmpty)
{
    EXPECT_EQ(obfuscate_emails_in_text(""), "");
}

TEST(EmailRedaction, PreservesTextAndPathsWithoutEmails)
{
    EXPECT_EQ(obfuscate_emails_in_text("Failed to open players/A-E/aragorn.json: Permission denied"),
        "Failed to open players/A-E/aragorn.json: Permission denied");
    EXPECT_EQ(obfuscate_emails_in_text("no-at-sign.example.com"), "no-at-sign.example.com");
}

TEST(EmailRedaction, ObfuscatesStandardEmailInOsErrorMessage)
{
    EXPECT_EQ(
        obfuscate_emails_in_text("Failed to write './accounts/P/player@example.com/account.json.tmp': Permission denied"),
        "Failed to write './accounts/P/pl***@ex***.com/account.json.tmp': Permission denied");
}

TEST(EmailRedaction, KeepsOneCharForShortLocalAndDomainLabels)
{
    EXPECT_EQ(obfuscate_emails_in_text("a@b.co"), "a***@b***.co");
    EXPECT_EQ(obfuscate_emails_in_text("ab@cd.io"), "a***@c***.io");
    EXPECT_EQ(obfuscate_emails_in_text("abc@def.org"), "ab***@de***.org");
}

TEST(EmailRedaction, HandlesDomainWithoutInteriorDot)
{
    EXPECT_EQ(obfuscate_emails_in_text("user@localhost"), "us***@l***");
    EXPECT_EQ(obfuscate_emails_in_text("user@.com"), "us***@.***");
    EXPECT_EQ(obfuscate_emails_in_text("user@host."), "us***@h***");
}

TEST(EmailRedaction, ObfuscatesPercentAndSpecialTokenCharactersInLocalPart)
{
    EXPECT_EQ(obfuscate_emails_in_text("canary%owner@example.com"), "ca***@ex***.com");
    EXPECT_EQ(obfuscate_emails_in_text("first.last+tag_1-2@sub.example.com"),
        "fi***@su***.com");
}

TEST(EmailRedaction, MasksMultipleAtSignsAndEdgeAtSigns)
{
    EXPECT_EQ(obfuscate_emails_in_text("foo@bar@example.com"), "***@***");
    EXPECT_EQ(obfuscate_emails_in_text("@example.com"), "***@***");
    EXPECT_EQ(obfuscate_emails_in_text("player@"), "***@***");
    EXPECT_EQ(obfuscate_emails_in_text("@"), "***@***");
}

TEST(EmailRedaction, ObfuscatesMultipleEmailsInSingleMessage)
{
    EXPECT_EQ(
        obfuscate_emails_in_text("rename accounts/a/alice@example.org to accounts/b/bob@sample.net failed: EEXIST"),
        "rename accounts/a/al***@ex***.org to accounts/b/bo***@sa***.net failed: EEXIST");
}

TEST(EmailRedaction, PreservesNonAsciiBytesAndHandlesUppercaseEmails)
{
    const std::string text = "caf\xC3\xA9 Alice.Smith@Example.COM\xFF";
    EXPECT_EQ(obfuscate_emails_in_text(text), "caf\xC3\xA9 Al***@Ex***.COM\xFF");
}

} // namespace
