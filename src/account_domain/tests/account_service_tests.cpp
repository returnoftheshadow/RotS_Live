#include "account_record_text.h"
#include "rots/account_domain/account_emails.h"
#include "rots/account_domain/account_service.h"
#include "rots/account_domain/identity_rules.h"

#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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

    StoreResult<AccountScan> scan_accounts() const override
    {
        ++lists;
        if (failing_step == Step::LIST) {
            return StoreResult<AccountScan>::failure(failure);
        }

        std::vector<AccountRecord> accounts;
        accounts.reserve(records.size());
        for (const std::pair<const std::string, AccountRecord>& entry : records) {
            accounts.push_back(entry.second);
        }
        return StoreResult<AccountScan>::success({ std::move(accounts), problems });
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
    AccountRecord at(std::string_view email = EMAIL) const
    {
        const auto found = records.find(email);
        if (found == records.end()) {
            return { };
        }
        return found->second;
    }

    std::map<std::string, AccountRecord, std::less<>> records; // Committed accounts by address.
    std::vector<ScanProblem> problems; // What every scan reports beside them.
    std::optional<Step> failing_step; // The step that fails, if any.
    StoreError failure = StoreError::IO_FAILURE; // What that step reports.
    int commits = 0; // Batches that published their accounts.
    mutable int lists = 0; // Calls to scan_accounts.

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

            if (fails) {
                return StoreStatus::failure(owner.failure);
            }
            return StoreStatus::success({ });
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
        mail.push_back('|');
        mail.append(subject);
        mail.push_back('|');
        mail.append(body);
        mails.push_back(std::move(mail));
        return !broken;
    }

    std::vector<std::string> mails; // Everything sent, including refused mail.
    bool broken = false; // Makes the mail system refuse.
};

// Why an operation failed, or nothing when it succeeded.
using Refusal = std::optional<AccountError>;

// Returns the failure reason from result, or std::nullopt on success.
template <class Value>
Refusal error_of(const AccountResult<Value>& result)
{
    if (result) {
        return std::nullopt;
    }
    return *result.error();
}

// What became of the stored account.
enum class Outcome { UNCHANGED,
    STORED };

// An operation that stores a change when run on make_full_record.
struct Change {
    std::string name; // Shown when the test fails.
    std::function<Refusal()> run; // Makes the change.
};

// Runs a service over in-memory stores and host ports.
class AccountServiceTest : public testing::Test {
protected:
    // Returns the serialized record text of the stored account at email.
    std::string stored_text(std::string_view email = EMAIL) const
    {
        const AccountRecord stored = store.at(email);
        return record_text(stored);
    }

    // Returns every mutating operation that succeeds on make_full_record.
    std::vector<Change> changes()
    {
        return {
            { "record_login_failure",
                [this]() -> Refusal {
                    const AccountStatus result = service.record_login_failure(EMAIL, "host", NOW);
                    return error_of(result);
                } },
            { "clear_login_failures",
                [this]() -> Refusal {
                    const AccountStatus result = service.clear_login_failures(EMAIL);
                    return error_of(result);
                } },
            { "start_verification",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.start_verification(EMAIL, NOW);
                    return error_of(result);
                } },
            { "confirm_verification",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.confirm_verification(EMAIL, "111111", "email-code", NOW);
                    return error_of(result);
                } },
            { "start_password_reset",
                [this]() -> Refusal {
                    const AccountResult<std::int64_t> result
                        = service.start_password_reset(EMAIL, NOW);
                    return error_of(result);
                } },
            { "complete_password_reset",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW);
                    return error_of(result);
                } },
            { "verify_email",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.verify_email(EMAIL, "Keeper", NOW);
                    return error_of(result);
                } },
            { "unverify_email",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.unverify_email(EMAIL, NOW);
                    return error_of(result);
                } },
            { "block_account",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.block_account(EMAIL, "Warden", "spam", NOW);
                    return error_of(result);
                } },
            { "unblock_account",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.unblock_account(EMAIL, NOW);
                    return error_of(result);
                } },
            { "reset_password",
                [this]() -> Refusal {
                    const AccountResult<AccountRecord> result
                        = service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW);
                    return error_of(result);
                } },
        };
    }

    // Expects each change to report expected while step fails with reason, and to leave the stored
    // account as outcome says.
    void expect_failure(Step step, StoreError reason, Refusal expected, Outcome outcome)
    {
        const std::vector<Change> operations = changes();
        for (const Change& change : operations) {
            SCOPED_TRACE(change.name);
            const AccountRecord before = make_full_record();
            const std::string before_text = record_text(before);
            store.put(before);
            store.failing_step = step;
            store.failure = reason;
            mail.mails.clear();
            EXPECT_EQ(change.run(), expected);
            if (outcome == Outcome::STORED) {
                EXPECT_NE(stored_text(), before_text);
            } else {
                EXPECT_EQ(stored_text(), before_text);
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
    const AccountResult<AccountRecord> created = service.register_account(" Play.er@Example.COM ", NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    AccountRecord expected;
    expected.account_name = "player";
    expected.normalized_email = "play.er@example.com";
    expected.password_hash = "hash:NewPass2";
    expected.password_salt = "new salt";
    expected.created_at = NOW;
    expected.updated_at = NOW;
    const std::string expected_text = record_text(expected);
    EXPECT_EQ(record_text(*created.value()), expected_text);
    EXPECT_EQ(stored_text("play.er@example.com"), expected_text);
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, RegisteringNumbersANameThatIsTaken)
{
    ASSERT_TRUE(service.register_account("player@one.example", NEW_PASSWORD, NOW));
    const AccountResult<AccountRecord> second = service.register_account("player@two.example", NEW_PASSWORD, NOW);
    ASSERT_TRUE(second);
    EXPECT_EQ(second.value()->account_name, "player1");
    const AccountResult<AccountRecord> third = service.register_account("player@three.example", NEW_PASSWORD, NOW);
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
    const AccountResult<AccountRecord> exhausted
        = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(exhausted), AccountError::NO_NAME_AVAILABLE);

    store.records.erase("holder999@example.com");
    const AccountResult<AccountRecord> created = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    EXPECT_EQ(created.value()->account_name, "player999");
}

TEST_F(AccountServiceTest, RegisteringReportsAnExistingAddressBeforeABadPassword)
{
    const AccountResult<AccountRecord> bad_email
        = service.register_account("player", NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(bad_email), AccountError::INVALID_INPUT);
    const AccountResult<AccountRecord> bad_password
        = service.register_account(EMAIL, "short", NOW);
    EXPECT_EQ(error_of(bad_password), AccountError::INVALID_INPUT);
    EXPECT_TRUE(store.records.empty());

    const AccountRecord existing = make_full_record();
    store.put(existing);
    const AccountResult<AccountRecord> duplicate
        = service.register_account("PLAYER@example.com", "short", NOW);
    EXPECT_EQ(error_of(duplicate), AccountError::ALREADY_EXISTS);
    EXPECT_EQ(stored_text(), record_text(existing));
}

TEST_F(AccountServiceTest, RegisteringJudgesThePasswordBeforeReadingEveryAccount)
{
    store.failing_step = Step::LIST;
    const AccountResult<AccountRecord> bad_password
        = service.register_account(EMAIL, "short", NOW);
    EXPECT_EQ(error_of(bad_password), AccountError::INVALID_INPUT);
    EXPECT_EQ(store.lists, 0);
    const AccountResult<AccountRecord> failed_list
        = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(failed_list), AccountError::STORAGE_FAILED);
    EXPECT_EQ(store.lists, 1);
}

TEST_F(AccountServiceTest, RegisteringStoresNothingWhenAnyStepFails)
{
    for (const Step step : { Step::LOAD, Step::LIST, Step::BEGIN, Step::STAGE, Step::COMMIT }) {
        store.failing_step = step;
        store.failure = StoreError::CORRUPT_DATA;
        const AccountResult<AccountRecord> failed
            = service.register_account(EMAIL, NEW_PASSWORD, NOW);
        EXPECT_EQ(error_of(failed), AccountError::STORAGE_FAILED)
            << "step " << static_cast<int>(step);
    }
    store.failing_step.reset();
    hasher.broken = true;
    const AccountResult<AccountRecord> no_hash = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(no_hash), AccountError::SECRET_UNAVAILABLE);
    EXPECT_TRUE(store.records.empty());
}

// Every kind of problem a store can report with an account.
constexpr std::array<ScanProblem::Kind, 7> ACCOUNT_PROBLEMS { ScanProblem::Kind::UNUSABLE_ENTRY,
    ScanProblem::Kind::OLD_ACCOUNT_RECORD, ScanProblem::Kind::ACCOUNT_WITHOUT_RECORD,
    ScanProblem::Kind::DAMAGED_ACCOUNT, ScanProblem::Kind::MISPLACED_ACCOUNT,
    ScanProblem::Kind::SHARED_ACCOUNT_NAME, ScanProblem::Kind::UNFINISHED_WRITE };

// Returns a problem that names these addresses and this account name, as far as they are known.
ScanProblem make_problem(ScanProblem::Kind kind, const std::string& folder_email,
    const std::string& record_email = "", const std::string& account_name = "")
{
    ScanProblem problem;
    problem.kind = kind;
    problem.location = "accounts/A-E/somewhere";
    problem.folder_email = folder_email;
    problem.record_email = record_email;
    problem.account_name = account_name;
    return problem;
}

TEST_F(AccountServiceTest, RegisteringWorksWhileOtherAccountsAreSetAside)
{
    for (const ScanProblem::Kind kind : ACCOUNT_PROBLEMS) {
        // The last has a similar address, and nothing is known of the second.
        store.problems.push_back(make_problem(kind, "other@example.com", "third@example.com", "other"));
        store.problems.push_back(make_problem(kind, ""));
        store.problems.push_back(make_problem(kind, "a" + EMAIL, EMAIL + ".org"));
    }
    const AccountResult<AccountRecord> created
        = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    EXPECT_EQ(created.value()->account_name, "player");
    EXPECT_EQ(store.records.size(), 1u);
}

TEST_F(AccountServiceTest, RegisteringReportsAnAccountInUseWhateverProblemNamesItsAddress)
{
    const AccountRecord existing = make_full_record();
    store.put(existing);
    for (const ScanProblem::Kind kind : ACCOUNT_PROBLEMS) {
        SCOPED_TRACE(static_cast<int>(kind));
        store.problems = { make_problem(kind, EMAIL, EMAIL, "player") };
        const AccountResult<AccountRecord> duplicate
            = service.register_account(EMAIL, NEW_PASSWORD, NOW);
        EXPECT_EQ(error_of(duplicate), AccountError::ALREADY_EXISTS);
    }
    EXPECT_EQ(stored_text(), record_text(existing));
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, RegisteringKeepsTheAddressesOfAnAccountThatIsSetAside)
{
    for (const ScanProblem::Kind kind : ACCOUNT_PROBLEMS) {
        SCOPED_TRACE(static_cast<int>(kind));
        const std::vector<ScanProblem> problems { make_problem(kind, EMAIL),
            make_problem(kind, "", EMAIL), make_problem(kind, "copy@example.com", EMAIL, "other"),
            make_problem(kind, EMAIL, "copy@example.com", "other") };
        for (const ScanProblem& problem : problems) {
            // The address can be in any problem, not only the first.
            store.problems = { make_problem(kind, "other@example.com"), problem };
            const AccountResult<AccountRecord> refused
                = service.register_account(" Player@EXAMPLE.com", NEW_PASSWORD, NOW);
            EXPECT_EQ(error_of(refused), AccountError::STORAGE_FAILED);
        }
    }
    EXPECT_TRUE(store.records.empty());
    EXPECT_EQ(store.commits, 0);

    store.problems.clear();
    EXPECT_TRUE(service.register_account(EMAIL, NEW_PASSWORD, NOW)) << "Once staff repaired it";
}

TEST_F(AccountServiceTest, RegisteringPassesOverTheNameOfAnAccountThatIsSetAside)
{
    AccountRecord healthy;
    healthy.account_name = "player1";
    healthy.normalized_email = "healthy@example.com";
    store.put(healthy);
    const ScanProblem::Kind kind = ScanProblem::Kind::MISPLACED_ACCOUNT;
    store.problems = { make_problem(kind, "", "other@example.com", "player"),
        make_problem(kind, "copy@example.com", "third@example.com", "player2") };
    const AccountResult<AccountRecord> created
        = service.register_account(EMAIL, NEW_PASSWORD, NOW);
    ASSERT_TRUE(created);
    EXPECT_EQ(created.value()->account_name, "player3");
}

TEST_F(AccountServiceTest, SigningInNeedsTheRightPasswordOnAVerifiedAccount)
{
    AccountRecord account = make_full_record();
    store.put(account);
    const AccountResult<AccountRecord> wrong_password = service.authenticate(EMAIL, "wrong");
    EXPECT_EQ(error_of(wrong_password), AccountError::REFUSED)
        << "a wrong password must not reveal that the address is unconfirmed";
    const AccountResult<AccountRecord> unverified = service.authenticate(EMAIL, OLD_PASSWORD);
    EXPECT_EQ(error_of(unverified), AccountError::VERIFICATION_PENDING);

    account.email_verified = true;
    store.put(account);
    const AccountResult<AccountRecord> signed_in
        = service.authenticate(" Player@Example.com", OLD_PASSWORD);
    ASSERT_TRUE(signed_in);
    EXPECT_EQ(record_text(*signed_in.value()), record_text(account));
    const AccountResult<AccountRecord> padded_password = service.authenticate(EMAIL, " OldPass1");
    EXPECT_EQ(error_of(padded_password), AccountError::REFUSED);
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, ABlockedAccountIsRefusedBeforeItsPasswordIsChecked)
{
    AccountRecord account = make_full_record();
    account.email_verified = true;
    account.blocked = true;
    store.put(account);
    const AccountResult<AccountRecord> blocked = service.authenticate(EMAIL, OLD_PASSWORD);
    EXPECT_EQ(error_of(blocked), AccountError::REFUSED);
    EXPECT_EQ(hasher.comparisons, 0);
}

TEST_F(AccountServiceTest, SigningInToAnUnknownAddressLooksLikeAWrongPassword)
{
    const AccountResult<AccountRecord> unknown = service.authenticate(EMAIL, OLD_PASSWORD);
    EXPECT_EQ(error_of(unknown), AccountError::REFUSED);
    const AccountResult<AccountRecord> malformed = service.authenticate("player", OLD_PASSWORD);
    EXPECT_EQ(error_of(malformed), AccountError::INVALID_INPUT);
    store.failing_step = Step::LOAD;
    const AccountResult<AccountRecord> load_failed = service.authenticate(EMAIL, OLD_PASSWORD);
    EXPECT_EQ(error_of(load_failed), AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, LoginFailuresAreCountedAndForgotten)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    ASSERT_TRUE(service.record_login_failure(EMAIL, "bad\x1bhost", NOW));
    expected.failed_login_count = 4;
    expected.failed_login_last_at = NOW;
    expected.failed_login_last_host = "badhost";
    EXPECT_EQ(stored_text(), record_text(expected));

    ASSERT_TRUE(service.clear_login_failures(EMAIL));
    expected.failed_login_count = 0;
    expected.failed_login_last_at = 0;
    expected.failed_login_last_host.clear();
    EXPECT_EQ(stored_text(), record_text(expected));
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
    const AccountResult<AccountRecord> too_soon = service.start_verification(EMAIL, 1059);
    EXPECT_EQ(error_of(too_soon), AccountError::RESEND_TOO_SOON);
    EXPECT_EQ(stored_text(), record_text(expected));
    EXPECT_TRUE(mail.mails.empty());

    const AccountResult<AccountRecord> started = service.start_verification(EMAIL, 1060);
    ASSERT_TRUE(started);
    expected.verification_code_hash = "hash:654321";
    expected.verification_code_sent_at = 1060;
    expected.verification_code_expires_at = 1960;
    expected.verification_attempt_count = 0;
    expected.verification_last_attempt_at = 0;
    expected.updated_at = 1060;
    const std::string expected_text = record_text(expected);
    EXPECT_EQ(stored_text(), expected_text);
    EXPECT_EQ(record_text(*started.value()), expected_text);
    const AccountEmail text = verification_email(EMAIL, NEW_CODE);
    const std::vector<std::string> mails { EMAIL + "|" + text.subject + "|" + text.body };
    EXPECT_EQ(mail.mails, mails);
}

TEST_F(AccountServiceTest, TheResendWaitCountsDownToTheSecondAnotherCodeMayBeSent)
{
    AccountRecord account = make_full_record();
    store.put(account);
    const auto expect_wait = [this](std::int64_t now, std::int64_t seconds) -> void {
        const AccountResult<std::int64_t> wait = service.verification_resend_wait(" Player@Example.com", now);
        ASSERT_TRUE(wait);
        EXPECT_EQ(*wait.value(), seconds) << "at " << now;
    };
    expect_wait(1000, 60);
    expect_wait(1059, 1);
    expect_wait(1060, 0);
    EXPECT_EQ(store.commits, 0);

    account.email_verified = true;
    store.put(account);
    expect_wait(1000, 0);
    EXPECT_TRUE(service.start_verification(EMAIL, 1000)) << "the two must agree";

    account.email_verified = false;
    account.verification_code_sent_at = 0;
    store.put(account);
    expect_wait(30, 0);

    const AccountResult<std::int64_t> unknown_wait
        = service.verification_resend_wait("unknown@example.com", NOW);
    EXPECT_EQ(error_of(unknown_wait), AccountError::NOT_FOUND);
    const AccountResult<std::int64_t> malformed_wait
        = service.verification_resend_wait("player", NOW);
    EXPECT_EQ(error_of(malformed_wait), AccountError::INVALID_INPUT);
    store.failing_step = Step::LOAD;
    const AccountResult<std::int64_t> failed_wait = service.verification_resend_wait(EMAIL, NOW);
    EXPECT_EQ(error_of(failed_wait), AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, AVerifiedAddressGetsNoVerificationMail)
{
    AccountRecord account = make_full_record();
    account.email_verified = true;
    store.put(account);
    EXPECT_TRUE(service.start_verification(EMAIL, NOW));
    EXPECT_TRUE(service.confirm_verification(EMAIL, "anything", "email-code", NOW));
    EXPECT_EQ(stored_text(), record_text(account));
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, ACodeIsNeitherStoredNorMailedWhenNoSecretCanBeMade)
{
    const AccountRecord before = make_full_record();
    store.put(before);
    codes.broken = true;
    const AccountResult<AccountRecord> verify_no_code = service.start_verification(EMAIL, NOW);
    EXPECT_EQ(error_of(verify_no_code), AccountError::SECRET_UNAVAILABLE);
    const AccountResult<std::int64_t> reset_no_code = service.start_password_reset(EMAIL, NOW);
    EXPECT_EQ(error_of(reset_no_code), AccountError::SECRET_UNAVAILABLE);
    codes.broken = false;
    hasher.broken = true;
    const AccountResult<AccountRecord> verify_no_hash = service.start_verification(EMAIL, NOW);
    EXPECT_EQ(error_of(verify_no_hash), AccountError::SECRET_UNAVAILABLE);
    const AccountResult<std::int64_t> reset_no_hash = service.start_password_reset(EMAIL, NOW);
    EXPECT_EQ(error_of(reset_no_hash), AccountError::SECRET_UNAVAILABLE);
    const AccountResult<AccountRecord> complete_no_hash
        = service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(complete_no_hash), AccountError::SECRET_UNAVAILABLE);
    const AccountResult<AccountRecord> admin_no_hash
        = service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW);
    EXPECT_EQ(error_of(admin_no_hash), AccountError::SECRET_UNAVAILABLE);
    EXPECT_EQ(stored_text(), record_text(before));
    EXPECT_TRUE(mail.mails.empty());
}

TEST_F(AccountServiceTest, ACodeStaysStoredWhenItsMailIsRefused)
{
    store.put(make_full_record());
    mail.broken = true;
    const AccountResult<AccountRecord> verify_failed = service.start_verification(EMAIL, NOW);
    EXPECT_EQ(error_of(verify_failed), AccountError::DELIVERY_FAILED);
    EXPECT_EQ(store.at().verification_code_hash, "hash:654321");
    const AccountResult<std::int64_t> reset_failed = service.start_password_reset(EMAIL, NOW);
    EXPECT_EQ(error_of(reset_failed), AccountError::DELIVERY_FAILED);
    EXPECT_EQ(store.at().password_reset_code_hash, "hash:654321");
}

TEST_F(AccountServiceTest, ConfirmingTheMailedCodeVerifiesTheAddress)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    const AccountResult<AccountRecord> expired
        = service.confirm_verification(EMAIL, "111111", "email-code", 1901);
    EXPECT_EQ(error_of(expired), AccountError::CODE_EXPIRED);
    const AccountResult<AccountRecord> blank
        = service.confirm_verification(EMAIL, " ", "email-code", 1900);
    EXPECT_EQ(error_of(blank), AccountError::INVALID_INPUT);
    EXPECT_EQ(stored_text(), record_text(expected));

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
    EXPECT_EQ(stored_text(), record_text(expected));
}

TEST_F(AccountServiceTest, WrongVerificationCodesAreStoredUntilTheCodeIsWithdrawn)
{
    store.put(make_full_record());
    const auto answer = [this](std::string_view code) -> Refusal {
        const AccountResult<AccountRecord> result
            = service.confirm_verification(EMAIL, code, "email-code", NOW);
        return error_of(result);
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
    const AccountResult<AccountRecord> failed
        = service.confirm_verification(EMAIL, "999999", "email-code", NOW);
    EXPECT_EQ(error_of(failed), AccountError::STORAGE_FAILED);
}

TEST_F(AccountServiceTest, EveryResetRequestGetsTheSameAnswer)
{
    AccountRecord account = make_full_record();
    store.put(account);
    const std::vector<std::string> quiet_addresses { "unknown@example.com", "malformed", EMAIL };
    for (const std::string& address : quiet_addresses) {
        const AccountResult<std::int64_t> answered = service.start_password_reset(address, 1059);
        ASSERT_TRUE(answered) << address;
        EXPECT_EQ(*answered.value(), 1959) << address;
    }
    EXPECT_EQ(stored_text(), record_text(account));
    EXPECT_TRUE(mail.mails.empty());

    const AccountResult<std::int64_t> answered = service.start_password_reset(EMAIL, 1060);
    ASSERT_TRUE(answered);
    EXPECT_EQ(*answered.value(), 1960);
    account.password_reset_code_hash = "hash:654321";
    account.password_reset_code_sent_at = 1060;
    account.password_reset_code_expires_at = 1960;
    account.password_reset_attempt_count = 0;
    account.updated_at = 1060;
    EXPECT_EQ(stored_text(), record_text(account));
    const AccountEmail text = password_reset_email(EMAIL, NEW_CODE);
    const std::vector<std::string> mails { EMAIL + "|" + text.subject + "|" + text.body };
    EXPECT_EQ(mail.mails, mails);
}

TEST_F(AccountServiceTest, AResetCodeStaysUsableAfterItIsChecked)
{
    const AccountRecord before = make_full_record();
    store.put(before);
    EXPECT_TRUE(service.check_reset_code(EMAIL, " 222222\n", 1900));
    EXPECT_TRUE(service.check_reset_code(EMAIL, "222222", 1900));
    const AccountStatus expired = service.check_reset_code(EMAIL, "222222", 1901);
    EXPECT_EQ(error_of(expired), AccountError::CODE_EXPIRED);
    EXPECT_EQ(stored_text(), record_text(before));
}

TEST_F(AccountServiceTest, AResetCodeForAnAccountThatHasNoneIsSimplyWrong)
{
    AccountRecord without_code = make_full_record();
    without_code.password_reset_code_hash.clear();
    store.put(without_code);
    const std::vector<std::string> addresses { "unknown@example.com", "malformed", EMAIL };
    for (const std::string& address : addresses) {
        const AccountStatus checked = service.check_reset_code(address, "222222", NOW);
        EXPECT_EQ(error_of(checked), AccountError::CODE_INVALID) << address;
    }
    EXPECT_EQ(store.commits, 0);
}

TEST_F(AccountServiceTest, WrongResetCodesAreStoredUntilTheCodeIsWithdrawn)
{
    store.put(make_full_record());
    const AccountStatus blank_guess = service.check_reset_code(EMAIL, "", NOW);
    EXPECT_EQ(error_of(blank_guess), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 2);
    // A bad password does not save the guess from being counted.
    const AccountResult<AccountRecord> bad_password_guess
        = service.complete_password_reset(EMAIL, "999999", "short", NOW);
    EXPECT_EQ(error_of(bad_password_guess), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 3);
    const AccountStatus fourth_guess = service.check_reset_code(EMAIL, "999999", NOW);
    EXPECT_EQ(error_of(fourth_guess), AccountError::CODE_INVALID);
    const AccountStatus fifth_guess = service.check_reset_code(EMAIL, "999999", NOW);
    EXPECT_EQ(error_of(fifth_guess), AccountError::CODE_EXHAUSTED);
    EXPECT_EQ(store.at().password_reset_code_hash, "");
    const AccountStatus after_withdraw = service.check_reset_code(EMAIL, "222222", NOW);
    EXPECT_EQ(error_of(after_withdraw), AccountError::CODE_INVALID);
    EXPECT_EQ(store.at().password_reset_attempt_count, 5);
}

TEST_F(AccountServiceTest, ResetCodesAreNotToldApartWhileTheAccountCannotBeWritten)
{
    const AccountRecord initial = make_full_record();
    const std::string before = record_text(initial);
    store.put(initial);
    for (const Step step : { Step::LOAD, Step::BEGIN, Step::STAGE, Step::COMMIT }) {
        SCOPED_TRACE(static_cast<int>(step));
        store.failing_step = step;
        for (const auto& [reason, expected] : { std::pair { StoreError::IO_FAILURE,
                                                    AccountError::STORAGE_FAILED },
                 std::pair { StoreError::RECOVERY_REQUIRED, AccountError::RECOVERY_REQUIRED } }) {
            store.failure = reason;
            const std::vector<std::string> candidate_codes { "222222", "999999", "" };
            const std::vector<std::string> candidate_passwords { NEW_PASSWORD, "short" };
            for (const std::string& code : candidate_codes) {
                SCOPED_TRACE("code \"" + code + "\"");
                const AccountStatus checked = service.check_reset_code(EMAIL, code, NOW);
                EXPECT_EQ(error_of(checked), expected);
                // Nor does an unacceptable password tell them apart.
                for (const std::string& password : candidate_passwords) {
                    const AccountResult<AccountRecord> completed
                        = service.complete_password_reset(EMAIL, code, password, NOW);
                    EXPECT_EQ(error_of(completed), expected);
                }
            }
        }
    }

    // The hasher failing too does not either.
    hasher.broken = true;
    const AccountResult<AccountRecord> broken_hasher_result
        = service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(broken_hasher_result), AccountError::RECOVERY_REQUIRED);
    EXPECT_EQ(stored_text(), before);

    store.failing_step.reset();
    EXPECT_TRUE(service.check_reset_code(EMAIL, "222222", NOW));
    EXPECT_EQ(store.commits, 1);
    EXPECT_EQ(stored_text(), before) << "a right code changes nothing";
}

TEST_F(AccountServiceTest, AnExpiredOrMissingResetCodeIsRefusedWithoutAWrite)
{
    AccountRecord account = make_full_record();
    store.put(account);
    store.failing_step = Step::COMMIT;
    const AccountStatus expired_right = service.check_reset_code(EMAIL, "222222", 1901);
    EXPECT_EQ(error_of(expired_right), AccountError::CODE_EXPIRED);
    const AccountStatus expired_wrong = service.check_reset_code(EMAIL, "999999", 1901);
    EXPECT_EQ(error_of(expired_wrong), AccountError::CODE_EXPIRED);
    account.password_reset_code_hash.clear();
    store.put(account);
    const AccountStatus missing_code = service.check_reset_code(EMAIL, "222222", NOW);
    EXPECT_EQ(error_of(missing_code), AccountError::CODE_INVALID);
}

TEST_F(AccountServiceTest, OnlySigningInLooksAtABlock)
{
    AccountRecord account = make_full_record();
    account.blocked = true;
    store.put(account);
    EXPECT_TRUE(service.confirm_verification(EMAIL, "111111", "email-code", NOW));
    EXPECT_TRUE(service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW));
    EXPECT_TRUE(store.at().blocked);
    const AccountResult<AccountRecord> blocked = service.authenticate(EMAIL, NEW_PASSWORD);
    EXPECT_EQ(error_of(blocked), AccountError::REFUSED);
}

TEST_F(AccountServiceTest, CompletingAResetReplacesThePasswordAndConfirmsTheAddress)
{
    AccountRecord expected = make_full_record();
    store.put(expected);
    const AccountResult<AccountRecord> bad_password
        = service.complete_password_reset(EMAIL, "222222", "lowercase1", NOW);
    EXPECT_EQ(error_of(bad_password), AccountError::INVALID_INPUT);
    EXPECT_EQ(stored_text(), record_text(expected)) << "the code stays usable";

    ASSERT_TRUE(service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW));
    const AccountRecord changed = store.at();
    EXPECT_EQ(changed.password_hash, "hash:NewPass2");
    EXPECT_EQ(changed.password_salt, "new salt");
    EXPECT_EQ(changed.password_reset_by, "forgot-password");
    EXPECT_EQ(changed.password_reset_at, NOW);
    EXPECT_EQ(changed.email_verified_by, "forgot-password");
    EXPECT_EQ(changed.failed_login_count, 0);
    EXPECT_EQ(changed.password_reset_code_hash, "");
    const AccountResult<AccountRecord> reused
        = service.complete_password_reset(EMAIL, "222222", NEW_PASSWORD, NOW);
    EXPECT_EQ(error_of(reused), AccountError::CODE_INVALID) << "a code works once";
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
    const AccountResult<AccountRecord> short_password
        = service.reset_password(EMAIL, "short", "Keeper", NOW);
    EXPECT_EQ(error_of(short_password), AccountError::INVALID_INPUT);
    EXPECT_EQ(stored_text(), record_text(expected));

    ASSERT_TRUE(service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", NOW));
    expected.password_hash = "hash:NewPass2";
    expected.password_salt = "new salt";
    expected.password_reset_by = "Keeper";
    expected.password_reset_at = NOW;
    expected.updated_at = NOW;
    EXPECT_EQ(stored_text(), record_text(expected));
}

TEST_F(AccountServiceTest, ChangesToUnknownAndMalformedAddressesAreToldApart)
{
    const std::vector<std::function<Refusal(std::string_view)>> calls {
        [this](std::string_view email) -> Refusal {
            const AccountStatus result = service.clear_login_failures(email);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result = service.start_verification(email, NOW);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result
                = service.confirm_verification(email, "111111", "email-code", NOW);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result = service.verify_email(email, "Keeper", NOW);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result = service.unverify_email(email, NOW);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result
                = service.block_account(email, "Warden", "spam", NOW);
            return error_of(result);
        },
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result = service.unblock_account(email, NOW);
            return error_of(result);
        },
        // The address is judged before the password.
        [this](std::string_view email) -> Refusal {
            const AccountResult<AccountRecord> result
                = service.reset_password(email, "short", "Keeper", NOW);
            return error_of(result);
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
        expect_failure(
            step, StoreError::IO_FAILURE, AccountError::STORAGE_FAILED, Outcome::UNCHANGED);
    }
}

TEST_F(AccountServiceTest, AnIncompleteRollbackIsReportedAsSuch)
{
    expect_failure(Step::COMMIT, StoreError::RECOVERY_REQUIRED, AccountError::RECOVERY_REQUIRED,
        Outcome::UNCHANGED);
}

TEST_F(AccountServiceTest, CharacterIndexesExpireOnlyWhenAWriteStopsHalfway)
{
    store.put(make_full_record());
    const std::uint64_t indexed = store.character_revision();
    ASSERT_TRUE(service.block_account(EMAIL, "Warden", "spam", NOW));
    EXPECT_TRUE(store.check_character_index(indexed)) << "the service never changes a roster";

    store.failing_step = Step::COMMIT;
    store.failure = StoreError::RECOVERY_REQUIRED;
    const AccountResult<AccountRecord> unblocked = service.unblock_account(EMAIL, NOW);
    EXPECT_EQ(error_of(unblocked), AccountError::RECOVERY_REQUIRED);
    const StoreStatus checked = store.check_character_index(indexed);
    ASSERT_FALSE(checked);
    EXPECT_EQ(*checked.error(), StoreError::RECOVERY_REQUIRED);
}

TEST_F(AccountServiceTest, APublishedWriteSucceedsEvenWhenItsCleanupFails)
{
    expect_failure(Step::COMMIT, StoreError::COMMITTED_CLEANUP_FAILED, std::nullopt,
        Outcome::STORED);
    store.commits = 0;
    ASSERT_TRUE(service.register_account("new@example.com", NEW_PASSWORD, NOW));
    EXPECT_EQ(store.commits, 1) << "a published write must not be repeated";
}
} // namespace
