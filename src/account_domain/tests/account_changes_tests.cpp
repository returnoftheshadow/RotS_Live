#include "account_record_text.h"
#include "rots/account_domain/account_changes.h"
#include "rots/account_domain/code_answers.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {
using namespace rots::account_domain;
using rots::account_domain::testing_support::make_full_record;
using rots::account_domain::testing_support::record_text;
using rots::persistence_dto::AccountRecord;

// Accepts a code whose hash is "hash:" followed by the code.
bool hash_matches(std::string_view code, std::string_view code_hash)
{
    return code_hash == "hash:" + std::string(code);
}

// Fails the test if a code is compared at all.
bool never_compared(std::string_view, std::string_view)
{
    ADD_FAILURE() << "the code was compared";
    return false;
}

TEST(AccountDomainChanges, ANewAccountHoldsItsIdentityAndNothingElse)
{
    AccountRecord record;
    fill_new_account(record, "player", "player@example.com", "hash", "salt", 50);
    AccountRecord expected;
    expected.account_name = "player";
    expected.normalized_email = "player@example.com";
    expected.password_hash = "hash";
    expected.password_salt = "salt";
    expected.created_at = 50;
    expected.updated_at = 50;
    EXPECT_EQ(record_text(record), record_text(expected));
}

TEST(AccountDomainChanges, ANewVerificationCodeStartsAFreshWindow)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    store_verification_code(record, "new hash", 2000);
    expected.verification_code_hash = "new hash";
    expected.verification_code_sent_at = 2000;
    expected.verification_code_expires_at = 2900;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    expected.updated_at = 2000;
    EXPECT_EQ(record_text(record), record_text(expected));
}

TEST(AccountDomainChanges, ANewResetCodeStartsAFreshWindow)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    store_reset_code(record, "new hash", 2000);
    expected.password_reset_code_hash = "new hash";
    expected.password_reset_code_sent_at = 2000;
    expected.password_reset_code_expires_at = 2900;
    expected.password_reset_attempt_count = 0;
    expected.updated_at = 2000;
    EXPECT_EQ(record_text(record), record_text(expected));
}

TEST(AccountDomainChanges, VerifyingAndUnverifyingWithdrawTheVerificationCode)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    expected.verification_code_hash.clear();
    expected.verification_code_sent_at = 0;
    expected.verification_code_expires_at = 0;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    expected.email_verified = true;
    expected.email_verified_by = "Keeper";
    expected.email_verified_at = 2000;
    expected.updated_at = 2000;
    mark_email_verified(record, "Keeper", 2000);
    EXPECT_EQ(record_text(record), record_text(expected));

    expected.email_verified = false;
    expected.email_verified_by.clear();
    expected.email_verified_at = 0;
    mark_email_unverified(record);
    EXPECT_EQ(record_text(record), record_text(expected)) << "updated_at stays";
}

TEST(AccountDomainChanges, BlockingRecordsWhoAndWhyAndUnblockingForgetsIt)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    mark_blocked(record, "Warden", "spam", 2000);
    expected.blocked = true;
    expected.blocked_by = "Warden";
    expected.block_reason = "spam";
    expected.blocked_at = 2000;
    expected.updated_at = 2000;
    EXPECT_EQ(record_text(record), record_text(expected));

    mark_unblocked(record);
    expected.blocked = false;
    expected.blocked_by.clear();
    expected.block_reason.clear();
    expected.blocked_at = 0;
    EXPECT_EQ(record_text(record), record_text(expected)) << "updated_at stays";
}

TEST(AccountDomainChanges, ReplacingThePasswordRecordsWhoResetIt)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    replace_password(record, "new hash", "new salt", "Keeper", 2000);
    expected.password_hash = "new hash";
    expected.password_salt = "new salt";
    expected.password_reset_by = "Keeper";
    expected.password_reset_at = 2000;
    expected.updated_at = 2000;
    EXPECT_EQ(record_text(record), record_text(expected));
}

// Long enough to live on the heap, where a view of a replaced field would dangle.
const std::string LONG_TEXT(100, 'x');

TEST(AccountDomainChanges, ABlockMayTakeItsTextsFromTheRecord)
{
    AccountRecord record = make_full_record();
    record.blocked_by = "forgot-password";
    record.block_reason = LONG_TEXT;
    mark_blocked(record, record.block_reason, record.blocked_by, 2000);
    EXPECT_EQ(record.blocked_by, LONG_TEXT);
    EXPECT_EQ(record.block_reason, "forgot-password");
    mark_blocked(record, record.blocked_by, record.blocked_by, 2000);
    EXPECT_EQ(record.blocked_by, LONG_TEXT);
    EXPECT_EQ(record.block_reason, LONG_TEXT);
}

TEST(AccountDomainChanges, ANewPasswordMayTakeItsTextsFromTheRecord)
{
    AccountRecord record = make_full_record();
    record.password_hash = "hash";
    record.password_salt = LONG_TEXT;
    record.password_reset_by = "someone";
    replace_password(
        record, record.password_salt, record.password_reset_by, record.password_hash, 2000);
    EXPECT_EQ(record.password_hash, LONG_TEXT);
    EXPECT_EQ(record.password_salt, "someone");
    EXPECT_EQ(record.password_reset_by, "hash");

    finish_password_reset(record, record.password_salt, record.password_hash, 2001);
    EXPECT_EQ(record.password_hash, "someone");
    EXPECT_EQ(record.password_salt, LONG_TEXT);
}

TEST(AccountDomainChanges, TheOtherChangesMayTakeTheirTextsFromTheRecord)
{
    AccountRecord record;
    record.account_name = "b@example.com";
    record.normalized_email = LONG_TEXT;
    fill_new_account(record, record.normalized_email, record.account_name, record.account_name,
        record.normalized_email, 50);
    EXPECT_EQ(record.account_name, LONG_TEXT);
    EXPECT_EQ(record.normalized_email, "b@example.com");
    EXPECT_EQ(record.password_hash, "b@example.com");
    EXPECT_EQ(record.password_salt, LONG_TEXT);

    record.verification_code_hash = LONG_TEXT;
    store_verification_code(record, record.verification_code_hash, 2000);
    EXPECT_EQ(record.verification_code_hash, LONG_TEXT);
    mark_email_verified(record, record.verification_code_hash, 2000);
    EXPECT_EQ(record.email_verified_by, LONG_TEXT);
    EXPECT_EQ(record.verification_code_hash, "");
    mark_email_verified(record, record.email_verified_by, 2001);
    EXPECT_EQ(record.email_verified_by, LONG_TEXT);

    record.password_reset_code_hash = LONG_TEXT;
    store_reset_code(record, record.password_reset_code_hash, 2000);
    EXPECT_EQ(record.password_reset_code_hash, LONG_TEXT);
    record.failed_login_last_host = "host";
    add_login_failure(record, record.failed_login_last_host, 2000);
    EXPECT_EQ(record.failed_login_last_host, "host");
}

TEST(AccountDomainChanges, LoginFailuresAreCountedAndForgottenWithoutAnUpdateTime)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    add_login_failure(record, "new\n.example.com", 2000);
    expected.failed_login_count = 4;
    expected.failed_login_last_at = 2000;
    expected.failed_login_last_host = "new.example.com";
    EXPECT_EQ(record_text(record), record_text(expected));

    forget_login_failures(record);
    expected.failed_login_count = 0;
    expected.failed_login_last_at = 0;
    expected.failed_login_last_host.clear();
    EXPECT_EQ(record_text(record), record_text(expected));
}

TEST(AccountDomainChanges, AnyTraceOfAFailedLoginCounts)
{
    AccountRecord record;
    EXPECT_FALSE(has_login_failures(record));
    record.failed_login_count = 1;
    EXPECT_TRUE(has_login_failures(record));
    record = { };
    record.failed_login_last_at = 1;
    EXPECT_TRUE(has_login_failures(record));
    record = { };
    record.failed_login_last_host = "host";
    EXPECT_TRUE(has_login_failures(record));
}

TEST(AccountDomainChanges, FinishingAResetConfirmsOnlyAnUnconfirmedAddress)
{
    AccountRecord record = make_full_record();
    record.email_verified = true;
    AccountRecord expected = record;
    finish_password_reset(record, "new hash", "new salt", 1800);
    expected.password_hash = "new hash";
    expected.password_salt = "new salt";
    expected.password_reset_by = "forgot-password";
    expected.password_reset_at = 1800;
    expected.password_reset_code_hash.clear();
    expected.password_reset_code_sent_at = 0;
    expected.password_reset_code_expires_at = 0;
    expected.password_reset_attempt_count = 0;
    expected.failed_login_count = 0;
    expected.failed_login_last_at = 0;
    expected.failed_login_last_host.clear();
    expected.updated_at = 1800;
    EXPECT_EQ(record_text(record), record_text(expected));

    record = make_full_record();
    finish_password_reset(record, "new hash", "new salt", 1800);
    expected.email_verified_by = "forgot-password";
    expected.email_verified_at = 1800;
    expected.verification_code_hash.clear();
    expected.verification_code_sent_at = 0;
    expected.verification_code_expires_at = 0;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    EXPECT_EQ(record_text(record), record_text(expected));
}

TEST(AccountDomainAnswers, APaddedVerificationCodeIsAcceptedInItsLastSecond)
{
    AccountRecord record = make_full_record();
    EXPECT_EQ(answer_verification_code(record, " 111111\r\n", "email-code", 1900, hash_matches),
        CodeAnswer::ACCEPTED);
    EXPECT_TRUE(record.email_verified);
    EXPECT_EQ(record.email_verified_by, "email-code");
    EXPECT_EQ(record.email_verified_at, 1900);
}

TEST(AccountDomainAnswers, VerificationRefusalsThatCompareNothingChangeNothing)
{
    AccountRecord record = make_full_record();
    const std::string before = record_text(record);
    EXPECT_EQ(answer_verification_code(record, "111111", "email-code", 1901, never_compared),
        CodeAnswer::EXPIRED);
    EXPECT_EQ(answer_verification_code(record, " \t", "email-code", 1901, never_compared),
        CodeAnswer::BLANK);
    EXPECT_EQ(record_text(record), before);

    record.email_verified = true;
    EXPECT_EQ(answer_verification_code(record, "111111", "email-code", 1901, never_compared),
        CodeAnswer::ALREADY_VERIFIED);
    EXPECT_EQ(answer_verification_code(record, "", "email-code", 1901, never_compared),
        CodeAnswer::BLANK);
    EXPECT_EQ(record.email_verified_by, "earlier");

    record = { };
    EXPECT_EQ(answer_verification_code(record, "111111", "email-code", 1500, never_compared),
        CodeAnswer::NOT_PENDING);
}

TEST(AccountDomainAnswers, TheFifthWrongVerificationCodeWithdrawsIt)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    for (int attempt = 3; attempt <= 4; ++attempt) {
        EXPECT_EQ(
            answer_verification_code(record, "999999", "email-code", 1500 + attempt, hash_matches),
            CodeAnswer::WRONG);
        expected.verification_attempt_count = attempt;
        expected.verification_last_attempt_at = 1500 + attempt;
        expected.updated_at = 1500 + attempt;
        EXPECT_EQ(record_text(record), record_text(expected));
    }

    EXPECT_EQ(answer_verification_code(record, "999999", "email-code", 1600, hash_matches),
        CodeAnswer::EXHAUSTED);
    expected.verification_attempt_count = 5;
    expected.verification_last_attempt_at = 1600;
    expected.updated_at = 1600;
    expected.verification_code_hash.clear();
    expected.verification_code_expires_at = 0;
    EXPECT_EQ(record_text(record), record_text(expected)) << "the sent time stays";
    EXPECT_EQ(answer_verification_code(record, "111111", "email-code", 1601, never_compared),
        CodeAnswer::NOT_PENDING);
}

TEST(AccountDomainAnswers, AnAcceptedResetCodeChangesNothing)
{
    AccountRecord record = make_full_record();
    const std::string before = record_text(record);
    EXPECT_EQ(answer_reset_code(record, "\t222222 ", 1900, hash_matches), CodeAnswer::ACCEPTED);
    EXPECT_EQ(answer_reset_code(record, "222222", 1901, never_compared), CodeAnswer::EXPIRED);
    EXPECT_EQ(record_text(record), before);

    record = { };
    EXPECT_EQ(answer_reset_code(record, "222222", 1500, never_compared), CodeAnswer::NOT_PENDING);
}

TEST(AccountDomainAnswers, ABlankResetCodeCountsAndTheFifthWrongOneWithdrawsIt)
{
    AccountRecord record = make_full_record();
    AccountRecord expected = record;
    EXPECT_EQ(answer_reset_code(record, " ", 1501, never_compared), CodeAnswer::WRONG);
    expected.password_reset_attempt_count = 2;
    expected.updated_at = 1501;
    EXPECT_EQ(record_text(record), record_text(expected));

    EXPECT_EQ(answer_reset_code(record, "999999", 1502, hash_matches), CodeAnswer::WRONG);
    EXPECT_EQ(answer_reset_code(record, "999999", 1503, hash_matches), CodeAnswer::WRONG);
    EXPECT_EQ(answer_reset_code(record, "999999", 1504, hash_matches), CodeAnswer::EXHAUSTED);
    expected.password_reset_attempt_count = 5;
    expected.updated_at = 1504;
    expected.password_reset_code_hash.clear();
    expected.password_reset_code_expires_at = 0;
    EXPECT_EQ(record_text(record), record_text(expected)) << "the sent time stays";
}
} // namespace
