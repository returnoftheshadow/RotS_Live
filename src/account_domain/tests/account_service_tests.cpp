#include "account_record_text.h"
#include "rots/account_domain/account_emails.h"
#include "rots/account_domain/account_service.h"
#include "rots/account_domain/identity_rules.h"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace rots::account_domain;
using namespace rots::storage_ports;
using rots::account_domain::testing_support::make_full_record;
using rots::account_domain::testing_support::record_text;
using rots::persistence_dto::AccountRecord;

const std::string EMAIL = "player@example.com";
const std::string OLD_PASSWORD = "OldPass1";
const std::string NEW_PASSWORD = "NewPass2";
const std::string NEW_CODE = "654321";
// Ten minutes after the codes in make_full_record were sent: both can still be answered, and
// new ones may be sent.
constexpr std::int64_t NOW = 1600;

// The store calls a test can make fail.
enum class Step { LOAD,
    LIST,
    BEGIN,
    STAGE,
    COMMIT };

// Keeps accounts in memory and publishes staged ones when their batch commits. One step can be
// made to fail.
class MemoryAccounts final : public AccountStore, public TransactionCoordinator {
public:
    StoreResult<AccountRecord> load_by_email(std::string_view normalized_email) const override
    {
        if (failing_step == Step::LOAD) {
            return StoreResult<AccountRecord>::failure(failure);
        }

        const auto found = records.find(normalized_email);
        if (found == records.end()) {
            return StoreResult<AccountRecord>::failure(StoreError::NOT_FOUND);
        }
        return StoreResult<AccountRecord>::success(found->second);
    }

    StoreStatus save(TransactionGuard&, const AccountRecord& account) override
    {
        if (failing_step == Step::STAGE) {
            return StoreStatus::failure(failure);
        }
        staged.push_back(account);
        return StoreStatus::success({ });
    }

    StoreResult<std::vector<AccountRecord>> list_all() const override
    {
        if (failing_step == Step::LIST) {
            return StoreResult<std::vector<AccountRecord>>::failure(failure);
        }

        std::vector<AccountRecord> accounts;
        for (const auto& entry : records) {
            accounts.push_back(entry.second);
        }
        return StoreResult<std::vector<AccountRecord>>::success(std::move(accounts));
    }

    StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
    {
        using Opened = StoreResult<std::unique_ptr<TransactionGuard>>;
        if (failing_step == Step::BEGIN) {
            return Opened::failure(failure);
        }
        staged.clear();
        return Opened::success(std::make_unique<Batch>(*this));
    }

    // Saves the account as earlier history, outside any batch.
    void put(const AccountRecord& account) { records[account.normalized_email] = account; }

    // The stored account at email, or an empty record.
    AccountRecord at(const std::string& email = EMAIL) const
    {
        const auto found = records.find(email);
        return found == records.end() ? AccountRecord { } : found->second;
    }

    std::map<std::string, AccountRecord, std::less<>> records; // Committed accounts by address.
    std::optional<Step> failing_step; // The step that fails, if any.
    StoreError failure = StoreError::IO_FAILURE; // What that step reports.
    int commits = 0; // Batches that published their accounts.

private:
    // The one open batch of its store.
    class Batch final : public TransactionGuard {
    public:
        explicit Batch(MemoryAccounts& store)
            : owner(store)
        {
        }

        void abort() noexcept override { owner.staged.clear(); }

        StoreStatus commit() override
        {
            const bool fails = owner.failing_step == Step::COMMIT;
            if (!fails || owner.failure == StoreError::COMMITTED_CLEANUP_FAILED) {
                for (const AccountRecord& account : owner.staged) {
                    owner.put(account);
                }
                ++owner.commits;
            }
            return fails ? StoreStatus::failure(owner.failure) : StoreStatus::success({ });
        }

    private:
        MemoryAccounts& owner; // Holds the staged and committed accounts.
    };

    std::vector<AccountRecord> staged; // Accounts saved in the open batch.
};

// Hashes "abc" to "hash:abc", and counts the comparisons asked of it.
class PlainHasher final : public PasswordHasher {
public:
    std::optional<HashedSecret> hash(std::string_view secret) override
    {
        if (broken) {
            return std::nullopt;
        }
        return HashedSecret { "hash:" + std::string(secret), "new salt" };
    }

    bool matches(std::string_view secret, std::string_view stored_hash) override
    {
        ++comparisons;
        return stored_hash == "hash:" + std::string(secret);
    }

    bool broken = false; // Makes hash fail.
    int comparisons = 0; // Calls to matches.
};

// Always hands out NEW_CODE.
class FixedCodes final : public SecretSource {
public:
    std::optional<std::string> six_digit_code() override
    {
        if (broken) {
            return std::nullopt;
        }
        return NEW_CODE;
    }

    bool broken = false; // Makes six_digit_code fail.
};

// Records each mail as "recipient|subject|body".
class Outbox final : public EmailDelivery {
public:
    bool send(std::string_view recipient, std::string_view subject, std::string_view body) override
    {
        std::string mail(recipient);
        mail.append("|").append(subject).append("|").append(body);
        mails.push_back(mail);
        return !broken;
    }

    std::vector<std::string> mails; // Everything sent, including refused mail.
    bool broken = false; // Makes the mail system refuse.
};

// Returns why an operation failed, or nothing when it succeeded.
template <class Value>
std::optional<AccountError> error_of(const AccountResult<Value>& result)
{
    if (result) {
        return std::nullopt;
    }
    return *result.error();
}

// An operation that stores a change when run on make_full_record.
struct Change {
    std::string name; // Shown when the test fails.
    std::function<std::optional<AccountError>()> run;
};

// Runs a service over in-memory stores and host ports.
class AccountServiceTest : public testing::Test {
protected:
    std::vector<Change> changes()
    {
        return {
            { "record_login_failure",
                [this] { return error_of(service.record_login_failure(EMAIL, "host", NOW)); } },
            { "clear_login_failures",
                [this] { return error_of(service.clear_login_failures(EMAIL)); } },
            { "start_verification",
                [this] { return error_of(service.start_verification(EMAIL, NOW)); } },
            { "confirm_verification",
                [this] {
                    return error_of(
                        service.confirm_verification(EMAIL, "111111", "email-code", NOW));
                } },
            { "start_password_reset",
                [this] { return error_of(service.start_password_reset(EMAIL, NOW)); } },
            { "complete_password_reset",
                [this] {
                    return error_of(
                        service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW));
                } },
            { "verify_email",
                [this] { return error_of(service.verify_email(EMAIL, "Keeper", NOW)); } },
            { "unverify_email", [this] { return error_of(service.unverify_email(EMAIL, NOW)); } },
            { "block_account",
                [this] { return error_of(service.block_account(EMAIL, "Warden", "spam", NOW)); } },
            { "unblock_account", [this] { return error_of(service.unblock_account(EMAIL, NOW)); } },
            { "reset_password",
                [this] {
                    return error_of(service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW));
                } },
        };
    }

    // Expects each change to report expected while step fails with reason, and to store the
    // account only when stored is true.
    void expect_failure(
        Step step, StoreError reason, std::optional<AccountError> expected, bool stored)
    {
        for (const Change& change : changes()) {
            SCOPED_TRACE(change.name);
            const AccountRecord before = make_full_record();
            store.put(before);
            store.failing_step = step;
            store.failure = reason;
            mail.mails.clear();
            EXPECT_EQ(change.run(), expected);
            EXPECT_EQ(record_text(store.at()) != record_text(before), stored);
            if (!stored) {
                EXPECT_TRUE(mail.mails.empty()) << "a code that was not stored was mailed";
            }
        }
    }

    MemoryAccounts store; // Holds no account until a test puts one there.
    PlainHasher hasher; // Reads the hashes in make_full_record.
    FixedCodes codes; // Source of every new code.
    Outbox mail; // Everything the service sent.
    AccountService service { { store, store, hasher, codes, mail } }; // Under test.
};

TEST_F(AccountServiceTest, RegisteringStoresAnUnverifiedAccountNamedAfterTheAddress)
{
    const auto created = service.register_account(" Play.er@Example.COM ", NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    AccountRecord expected;
    expected.account_name = "player";
    expected.normalized_email = "play.er@example.com";
    expected.password_hash = "hash:NewPass2";
    expected.password_salt = "new salt";
    expected.created_at = NOW;
    expected.updated_at = NOW;
    EXPECT_EQ(record_text(*created.value()), record_text(expected));
    EXPECT_EQ(record_text(store.at("play.er@example.com")), record_text(expected));
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, RegisteringNumbersANameThatIsTaken)
{
    ASSERT_TRUE(service.register_account("player@one.example", NEW_PASSWORD, NOW));
    const auto second = service.register_account("player@two.example", NEW_PASSWORD, NOW);
    ASSERT_TRUE(second);
    EXPECT_EQ(second.value()->account_name, "player1");
    const auto third = service.register_account("player@three.example", NEW_PASSWORD, NOW);
    ASSERT_TRUE(third);
    EXPECT_EQ(third.value()->account_name, "player2");
}

TEST_F(AccountServiceTest, RegisteringGivesUpWhenEveryNameIsTaken)
{
    for (int sequence = 0; sequence < 1000; ++sequence) {
        AccountRecord account;
        account.account_name = account_name_candidate(EMAIL, sequence);
        account.normalized_email = "holder" + std::to_string(sequence) + "@example.com";
        store.put(account);
    }
    EXPECT_EQ(error_of(service.register_account(EMAIL, NEW_PASSWORD, NOW)),
        AccountError::NO_NAME_AVAILABLE);

    store.records.erase("holder999@example.com");
    const auto created = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    EXPECT_EQ(created.value()->account_name, "player999");
}

TEST_F(AccountServiceTest, RegisteringReportsAnExistingAddressBeforeABadPassword)
{
    EXPECT_EQ(error_of(service.register_account("player", NEW_PASSWORD, NOW)),
        AccountError::INVALID_INPUT);
    EXPECT_EQ(error_of(service.register_account(EMAIL, "short", NOW)), AccountError::INVALID_INPUT);
    EXPECT_TRUE(store.records.empty());

    store.put(make_full_record());
    EXPECT_EQ(error_of(service.register_account("PLAYER@example.com", "short", NOW)),
        AccountError::ALREADY_EXISTS);
    EXPECT_EQ(record_text(store.at()), record_text(make_full_record()));
}

TEST_F(AccountServiceTest, RegisteringStoresNothingWhenAnyStepFails)
{
    for (const Step step : { Step::LOAD, Step::LIST, Step::BEGIN, Step::STAGE, Step::COMMIT }) {
        store.failing_step = step;
        store.failure = StoreError::CORRUPT_DATA;
        EXPECT_EQ(error_of(service.register_account(EMAIL, NEW_PASSWORD, NOW)),
            AccountError::STORAGE_FAILED)
            << "step " << static_cast<int>(step);
    }
    store.failing_step.reset();
    hasher.broken = true;
    EXPECT_EQ(error_of(service.register_account(EMAIL, NEW_PASSWORD, NOW)),
        AccountError::SECRET_UNAVAILABLE);
    EXPECT_TRUE(store.records.empty());
}

TEST_F(AccountServiceTest, SigningInNeedsTheRightPasswordOnAVerifiedAccount)
{
    AccountRecord account = make_full_record();
    store.put(account);
    EXPECT_EQ(error_of(service.authenticate(EMAIL, "wrong")), AccountError::REFUSED)
        << "a wrong password must not reveal that the address is unconfirmed";
    EXPECT_EQ(
        error_of(service.authenticate(EMAIL, OLD_PASSWORD)), AccountError::VERIFICATION_PENDING);

    account.email_verified = true;
    store.put(account);
    const auto signed_in = service.authenticate(" Player@Example.com", OLD_PASSWORD);
    ASSERT_TRUE(signed_in);
    EXPECT_EQ(record_text(*signed_in.value()), record_text(account));
    EXPECT_EQ(error_of(service.authenticate(EMAIL, " OldPass1")), AccountError::REFUSED);
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, ABlockedAccountIsRefusedBeforeItsPasswordIsChecked)
{
    AccountRecord account = make_full_record();
    account.email_verified = true;
    account.blocked = true;
    store.put(account);
    EXPECT_EQ(error_of(service.authenticate(EMAIL, OLD_PASSWORD)), AccountError::REFUSED);
    EXPECT_EQ(hasher.comparisons, 0);
}

TEST_F(AccountServiceTest, SigningInToAnUnknownAddressLooksLikeAWrongPassword)
{
    EXPECT_EQ(error_of(service.authenticate(EMAIL, OLD_PASSWORD)), AccountError::REFUSED);
    EXPECT_EQ(error_of(service.authenticate("player", OLD_PASSWORD)), AccountError::INVALID_INPUT);
    store.failing_step = Step::LOAD;
    EXPECT_EQ(error_of(service.authenticate(EMAIL, OLD_PASSWORD)), AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, LoginFailuresAreCountedAndForgotten)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    ASSERT_TRUE(service.record_login_failure(EMAIL, "bad\x1bhost", NOW));
    expected.failed_login_count = 4;
    expected.failed_login_last_at = NOW;
    expected.failed_login_last_host = "badhost";
    EXPECT_EQ(record_text(store.at()), record_text(expected));

    ASSERT_TRUE(service.clear_login_failures(EMAIL));
    expected.failed_login_count = 0;
    expected.failed_login_last_at = 0;
    expected.failed_login_last_host.clear();
    EXPECT_EQ(record_text(store.at()), record_text(expected));
    EXPECT_EQ(store.commits, 2);
    ASSERT_TRUE(service.clear_login_failures(EMAIL));
    EXPECT_EQ(store.commits, 2) << "there was nothing left to forget";
}

TEST_F(AccountServiceTest, AFailedLoginToAnUnknownAddressIsIgnored)
{
    EXPECT_TRUE(service.record_login_failure(EMAIL, "host", NOW));
    EXPECT_TRUE(service.record_login_failure("player", "host", NOW));
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, StartingVerificationStoresTheCodeAndMailsIt)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    EXPECT_EQ(error_of(service.start_verification(EMAIL, 1059)), AccountError::RESEND_TOO_SOON);
    EXPECT_EQ(record_text(store.at()), record_text(expected));
    EXPECT_TRUE(mail.mails.empty());

    const auto started = service.start_verification(EMAIL, 1060);
    ASSERT_TRUE(started);
    expected.verification_code_hash = "hash:654321";
    expected.verification_code_sent_at = 1060;
    expected.verification_code_expires_at = 1960;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    expected.updated_at = 1060;
    EXPECT_EQ(record_text(store.at()), record_text(expected));
    EXPECT_EQ(record_text(*started.value()), record_text(expected));
    const AccountEmail text = verification_email(EMAIL, NEW_CODE);
    const std::vector<std::string> mails { EMAIL + "|" + text.subject + "|" + text.body };
    EXPECT_EQ(mail.mails, mails);
}

TEST_F(AccountServiceTest, AVerifiedAddressGetsNoVerificationMail)
{
    AccountRecord account = make_full_record();
    account.email_verified = true;
    store.put(account);
    EXPECT_TRUE(service.start_verification(EMAIL, NOW));
    EXPECT_TRUE(service.confirm_verification(EMAIL, "anything", "email-code", NOW));
    EXPECT_EQ(record_text(store.at()), record_text(account));
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, ACodeIsNeitherStoredNorMailedWhenNoSecretCanBeMade)
{
    store.put(make_full_record());
    codes.broken = true;
    EXPECT_EQ(error_of(service.start_verification(EMAIL, NOW)), AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(error_of(service.start_password_reset(EMAIL, NOW)), AccountError::SECRET_UNAVAILABLE);
    codes.broken = false;
    hasher.broken = true;
    EXPECT_EQ(error_of(service.start_verification(EMAIL, NOW)), AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(error_of(service.start_password_reset(EMAIL, NOW)), AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(error_of(service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW)),
        AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(error_of(service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW)),
        AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(record_text(store.at()), record_text(make_full_record()));
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, ACodeStaysStoredWhenItsMailIsRefused)
{
    store.put(make_full_record());
    mail.broken = true;
    EXPECT_EQ(error_of(service.start_verification(EMAIL, NOW)), AccountError::DELIVERY_FAILED);
    EXPECT_EQ(store.at().verification_code_hash, "hash:654321");
    EXPECT_EQ(error_of(service.start_password_reset(EMAIL, NOW)), AccountError::DELIVERY_FAILED);
    EXPECT_EQ(store.at().password_reset_code_hash, "hash:654321");
}

TEST_F(AccountServiceTest, ConfirmingTheMailedCodeVerifiesTheAddress)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    EXPECT_EQ(error_of(service.confirm_verification(EMAIL, "111111", "email-code", 1901)),
        AccountError::CODE_EXPIRED);
    EXPECT_EQ(error_of(service.confirm_verification(EMAIL, " ", "email-code", 1900)),
        AccountError::INVALID_INPUT);
    EXPECT_EQ(record_text(store.at()), record_text(expected));

    ASSERT_TRUE(service.confirm_verification(EMAIL, " 111111 ", "email-code", 1900));
    expected.email_verified = true;
    expected.email_verified_by = "email-code";
    expected.email_verified_at = 1900;
    expected.verification_code_hash.clear();
    expected.verification_code_sent_at = 0;
    expected.verification_code_expires_at = 0;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    expected.updated_at = 1900;
    EXPECT_EQ(record_text(store.at()), record_text(expected));
}

TEST_F(AccountServiceTest, WrongVerificationCodesAreStoredUntilTheCodeIsWithdrawn)
{
    store.put(make_full_record());
    const auto answer = [this](std::string_view code) {
        return error_of(service.confirm_verification(EMAIL, code, "email-code", NOW));
    };
    EXPECT_EQ(answer("999999"), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().verification_attempt_count, 3);
    EXPECT_EQ(answer("999999"), AccountError::CODE_INVALID);
    EXPECT_EQ(answer("999999"), AccountError::CODE_EXHAUSTED);
    EXPECT_EQ(store.at().verification_attempt_count, 5);
    EXPECT_EQ(store.at().verification_code_hash, "");
    EXPECT_EQ(answer("111111"), AccountError::NO_CODE_PENDING);
}

TEST_F(AccountServiceTest, AWrongVerificationCodeThatCannotBeCountedIsAStorageFailure)
{
    store.put(make_full_record());
    store.failing_step = Step::COMMIT;
    EXPECT_EQ(error_of(service.confirm_verification(EMAIL, "999999", "email-code", NOW)),
        AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, EveryResetRequestGetsTheSameAnswer)
{
    AccountRecord account = make_full_record();
    store.put(account);
    const std::vector<std::string> quiet_addresses { "unknown@example.com", "malformed", EMAIL };
    for (const std::string& address : quiet_addresses) {
        const auto answered = service.start_password_reset(address, 1059);
        ASSERT_TRUE(answered) << address;
        EXPECT_EQ(*answered.value(), 1959) << address;
    }
    EXPECT_EQ(record_text(store.at()), record_text(account));
    EXPECT_TRUE(mail.mails.empty());

    const auto answered = service.start_password_reset(EMAIL, 1060);
    ASSERT_TRUE(answered);
    EXPECT_EQ(*answered.value(), 1960);
    account.password_reset_code_hash = "hash:654321";
    account.password_reset_code_sent_at = 1060;
    account.password_reset_code_expires_at = 1960;
    account.password_reset_attempt_count = 0;
    account.updated_at = 1060;
    EXPECT_EQ(record_text(store.at()), record_text(account));
    const AccountEmail text = password_reset_email(EMAIL, NEW_CODE);
    const std::vector<std::string> mails { EMAIL + "|" + text.subject + "|" + text.body };
    EXPECT_EQ(mail.mails, mails);
}

TEST_F(AccountServiceTest, AResetCodeStaysUsableAfterItIsChecked)
{
    store.put(make_full_record());
    EXPECT_TRUE(service.check_reset_code(EMAIL, " 222222\n", 1900));
    EXPECT_TRUE(service.check_reset_code(EMAIL, "222222", 1900));
    EXPECT_EQ(
        error_of(service.check_reset_code(EMAIL, "222222", 1901)), AccountError::CODE_EXPIRED);
    EXPECT_EQ(record_text(store.at()), record_text(make_full_record()));
}

TEST_F(AccountServiceTest, AResetCodeForAnAccountThatHasNoneIsSimplyWrong)
{
    AccountRecord without_code = make_full_record();
    without_code.password_reset_code_hash.clear();
    store.put(without_code);
    const std::vector<std::string> addresses { "unknown@example.com", "malformed", EMAIL };
    for (const std::string& address : addresses) {
        EXPECT_EQ(
            error_of(service.check_reset_code(address, "222222", NOW)), AccountError::CODE_INVALID)
            << address;
    }
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, WrongResetCodesAreStoredUntilTheCodeIsWithdrawn)
{
    store.put(make_full_record());
    EXPECT_EQ(error_of(service.check_reset_code(EMAIL, "", NOW)), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 2);
    // A bad password does not save the guess from being counted.
    EXPECT_EQ(error_of(service.complete_password_reset(EMAIL, "999999", "short", NOW)),
        AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 3);
    EXPECT_EQ(error_of(service.check_reset_code(EMAIL, "999999", NOW)), AccountError::CODE_INVALID);
    EXPECT_EQ(
        error_of(service.check_reset_code(EMAIL, "999999", NOW)), AccountError::CODE_EXHAUSTED);
    EXPECT_EQ(store.at().password_reset_code_hash, "");
    EXPECT_EQ(error_of(service.check_reset_code(EMAIL, "222222", NOW)), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 5);
}

TEST_F(AccountServiceTest, AWrongResetCodeIsWrongEvenWhenItCannotBeCounted)
{
    store.put(make_full_record());
    store.failing_step = Step::COMMIT;
    EXPECT_EQ(error_of(service.check_reset_code(EMAIL, "999999", NOW)), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 1);
    store.failing_step = Step::LOAD;
    EXPECT_EQ(
        error_of(service.check_reset_code(EMAIL, "222222", NOW)), AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, CompletingAResetReplacesThePasswordAndConfirmsTheAddress)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    EXPECT_EQ(error_of(service.complete_password_reset(EMAIL, "222222", "lowercase1", NOW)),
        AccountError::INVALID_INPUT);
    EXPECT_EQ(record_text(store.at()), record_text(expected)) << "the code stays usable";

    ASSERT_TRUE(service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW));
    const AccountRecord changed = store.at();
    EXPECT_EQ(changed.password_hash, "hash:NewPass2");
    EXPECT_EQ(changed.password_salt, "new salt");
    EXPECT_EQ(changed.password_reset_by, "forgot-password");
    EXPECT_EQ(changed.password_reset_at, NOW);
    EXPECT_EQ(changed.email_verified_by, "forgot-password");
    EXPECT_EQ(changed.failed_login_count, 0);
    EXPECT_EQ(changed.password_reset_code_hash, "");
    EXPECT_EQ(error_of(service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW)),
        AccountError::CODE_INVALID)
        << "a code works once";
    EXPECT_TRUE(service.authenticate(EMAIL, NEW_PASSWORD));
}

TEST_F(AccountServiceTest, AdministratorsVerifyBlockAndUndoBoth)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    ASSERT_TRUE(service.verify_email(EMAIL, "Keeper", 2000));
    EXPECT_TRUE(store.at().email_verified);
    EXPECT_EQ(store.at().email_verified_by, "Keeper");
    EXPECT_EQ(store.at().updated_at, 2000);
    ASSERT_TRUE(service.unverify_email(EMAIL, 2001));
    EXPECT_FALSE(store.at().email_verified);
    EXPECT_EQ(store.at().email_verified_by, "");
    EXPECT_EQ(store.at().updated_at, 2001);

    ASSERT_TRUE(service.block_account(EMAIL, "Warden", "spam", 2002));
    EXPECT_TRUE(store.at().blocked);
    EXPECT_EQ(store.at().blocked_by, "Warden");
    EXPECT_EQ(store.at().block_reason, "spam");
    EXPECT_EQ(store.at().blocked_at, 2002);
    EXPECT_EQ(store.at().updated_at, 2002);
    ASSERT_TRUE(service.unblock_account(EMAIL, 2003));
    EXPECT_FALSE(store.at().blocked);
    EXPECT_EQ(store.at().block_reason, "");
    EXPECT_EQ(store.at().updated_at, 2003);
}

TEST_F(AccountServiceTest, AnAdministratorsPasswordMustMeetTheRules)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    EXPECT_EQ(error_of(service.reset_password(EMAIL, "short", "Keeper", NOW)),
        AccountError::INVALID_INPUT);
    EXPECT_EQ(record_text(store.at()), record_text(expected));

    ASSERT_TRUE(service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW));
    expected.password_hash = "hash:NewPass2";
    expected.password_salt = "new salt";
    expected.password_reset_by = "Keeper";
    expected.password_reset_at = NOW;
    expected.updated_at = NOW;
    EXPECT_EQ(record_text(store.at()), record_text(expected));
}

TEST_F(AccountServiceTest, ChangesToUnknownAndMalformedAddressesAreToldApart)
{
    const std::vector<std::function<std::optional<AccountError>(std::string_view)>> calls {
        [this](std::string_view email) { return error_of(service.clear_login_failures(email)); },
        [this](std::string_view email) { return error_of(service.start_verification(email, NOW)); },
        [this](std::string_view email) {
            return error_of(service.confirm_verification(email, "111111", "email-code", NOW));
        },
        [this](std::string_view email) {
            return error_of(service.verify_email(email, "Keeper", NOW));
        },
        [this](std::string_view email) { return error_of(service.unverify_email(email, NOW)); },
        [this](std::string_view email) {
            return error_of(service.block_account(email, "Warden", "spam", NOW));
        },
        [this](std::string_view email) { return error_of(service.unblock_account(email, NOW)); },
        // The address is judged before the password.
        [this](std::string_view email) {
            return error_of(service.reset_password(email, "short", "Keeper", NOW));
        },
    };
    for (std::size_t index = 0; index < calls.size(); ++index) {
        SCOPED_TRACE(index);
        EXPECT_EQ(calls[index](EMAIL), AccountError::NOT_FOUND);
        EXPECT_EQ(calls[index]("player"), AccountError::INVALID_INPUT);
    }
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, AFailedReadOrWriteChangesNothing)
{
    for (const Step step : { Step::LOAD, Step::BEGIN, Step::STAGE, Step::COMMIT }) {
        SCOPED_TRACE(static_cast<int>(step));
        expect_failure(step, StoreError::IO_FAILURE, AccountError::STORAGE_FAILED, false);
    }
}

TEST_F(AccountServiceTest, AnIncompleteRollbackIsReportedAsSuch)
{
    expect_failure(
        Step::COMMIT, StoreError::RECOVERY_REQUIRED, AccountError::RECOVERY_REQUIRED, false);
}

TEST_F(AccountServiceTest, APublishedWriteSucceedsEvenWhenItsCleanupFails)
{
    expect_failure(Step::COMMIT, StoreError::COMMITTED_CLEANUP_FAILED, std::nullopt, true);
    store.commits = 0;
    ASSERT_TRUE(service.register_account("new@example.com", NEW_PASSWORD, NOW));
    EXPECT_EQ(store.commits, 1) << "a published write must not be repeated";
}
} // namespace
