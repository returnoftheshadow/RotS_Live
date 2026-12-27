#include "rots/account_domain/account_service.h"
#include "rots/account_domain/account_changes.h"
#include "rots/account_domain/account_emails.h"
#include "rots/account_domain/code_answers.h"
#include "rots/account_domain/identity_rules.h"
#include "rots/account_domain/mailed_code.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>

namespace rots::account_domain {
using persistence_dto::AccountRecord;
using storage_ports::AccountStore;
using storage_ports::ScanProblem;
using storage_ports::StoreError;

namespace {
    using AccountOutcome = AccountResult<AccountRecord>;

    AccountStatus done()
    {
        return AccountStatus::success({ });
    }

    // Keeps whether the operation succeeded and drops the account.
    AccountStatus status_of(const AccountOutcome& outcome)
    {
        if (!outcome) {
            return AccountStatus::failure(*outcome.error());
        }
        return done();
    }

    // Maps a store error to RECOVERY_REQUIRED or STORAGE_FAILED.
    AccountError storage_failure(StoreError reason)
    {
        if (reason == StoreError::RECOVERY_REQUIRED) {
            return AccountError::RECOVERY_REQUIRED;
        }
        return AccountError::STORAGE_FAILED;
    }

    // True when load failed because the address is unknown or malformed, not because of the store.
    bool no_such_account(AccountError reason)
    {
        return reason == AccountError::NOT_FOUND || reason == AccountError::INVALID_INPUT;
    }

    // Returns the refusal for a wrong code that was counted. answer is WRONG or EXHAUSTED.
    AccountError counted_refusal(CodeAnswer answer)
    {
        if (answer == CodeAnswer::EXHAUSTED) {
            return AccountError::CODE_EXHAUSTED;
        }
        return AccountError::CODE_INVALID;
    }

    // True when an account that was set aside may be the one at this address.
    bool set_aside(const AccountStore::AccountScan& scan, std::string_view normalized_email)
    {
        return std::any_of(scan.problems.begin(), scan.problems.end(),
            [normalized_email](const ScanProblem& problem) -> bool {
                return problem.folder_email == normalized_email
                    || problem.record_email == normalized_email;
            });
    }

    // Returns a name for the address that no account in scan has, usable or not, or nothing when
    // every candidate is taken.
    std::optional<std::string> free_account_name(
        const AccountStore::AccountScan& scan, std::string_view normalized_email)
    {
        std::set<std::string_view> taken_names;
        for (const AccountRecord& account : scan.accounts) {
            taken_names.insert(account.account_name);
        }

        for (const ScanProblem& problem : scan.problems) {
            taken_names.insert(problem.account_name);
        }

        for (int sequence = 0; sequence < ACCOUNT_NAME_CANDIDATES; ++sequence) {
            std::string candidate = account_name_candidate(normalized_email, sequence);
            if (taken_names.count(candidate) == 0) {
                return candidate;
            }
        }
        return std::nullopt;
    }

    // Returns the code test that code_answers.h asks for. hasher must outlive it.
    auto hash_check(PasswordHasher& hasher)
    {
        return [&hasher](std::string_view code, std::string_view code_hash) -> bool {
            return hasher.matches(code, code_hash);
        };
    }
} // namespace

// A code to mail and the hash to store for it.
struct AccountService::NewCode {
    std::string digits; // The code as mailed.
    std::string hash; // Its verifier, as stored.
};

AccountResult<AccountRecord> AccountService::load(std::string_view email) const
{
    if (check_email(email)) {
        return AccountOutcome::failure(AccountError::INVALID_INPUT);
    }

    const std::string key = normalize_identity(email);
    const storage_ports::StoreResult<AccountRecord> loaded = services.accounts.load_by_email(key);
    if (loaded) {
        return AccountOutcome::success(*loaded.value());
    }

    const StoreError store_error = *loaded.error();
    if (store_error == StoreError::NOT_FOUND) {
        return AccountOutcome::failure(AccountError::NOT_FOUND);
    }

    const AccountError error = storage_failure(store_error);
    return AccountOutcome::failure(error);
}

AccountResult<AccountRecord> AccountService::save(const AccountRecord& account)
{
    const storage_ports::StoreResult<std::unique_ptr<storage_ports::TransactionGuard>> opened = services.transactions.begin_write();
    if (!opened) {
        const AccountError error = storage_failure(*opened.error());
        return AccountOutcome::failure(error);
    }

    storage_ports::TransactionGuard& batch = **opened.value();
    const storage_ports::StoreStatus staged = services.accounts.save(batch, account);
    if (!staged) {
        const AccountError error = storage_failure(*staged.error());
        return AccountOutcome::failure(error);
    }

    // A commit that only failed to clean up has stored the account, so it is a success here.
    const storage_ports::StoreStatus committed = services.transactions.commit_unindexed_change(batch);
    if (!storage_ports::published(committed)) {
        const AccountError error = storage_failure(*committed.error());
        return AccountOutcome::failure(error);
    }
    return AccountOutcome::success(account);
}

std::optional<AccountService::NewCode> AccountService::make_code()
{
    const std::optional<std::string> digits = services.secrets.six_digit_code();
    if (!digits) {
        return std::nullopt;
    }

    const std::optional<HashedSecret> secret = services.hasher.hash(*digits);
    if (!secret) {
        return std::nullopt;
    }
    return NewCode { *digits, secret->hash };
}

AccountResult<AccountRecord> AccountService::register_account(
    std::string_view email, std::string_view password, std::int64_t now)
{
    const AccountOutcome existing = load(email);
    if (existing) {
        return AccountOutcome::failure(AccountError::ALREADY_EXISTS);
    }

    if (*existing.error() != AccountError::NOT_FOUND) {
        return existing;
    }

    // Judged before the search for a name, which reads every account.
    if (check_password(password)) {
        return AccountOutcome::failure(AccountError::INVALID_INPUT);
    }

    const storage_ports::StoreResult<AccountStore::AccountScan> scan = services.accounts.scan_accounts();
    if (!scan) {
        const AccountError error = storage_failure(*scan.error());
        return AccountOutcome::failure(error);
    }

    const std::string key = normalize_identity(email);
    if (set_aside(*scan.value(), key)) {
        return AccountOutcome::failure(AccountError::STORAGE_FAILED);
    }

    const std::optional<std::string> account_name = free_account_name(*scan.value(), key);
    if (!account_name) {
        return AccountOutcome::failure(AccountError::NO_NAME_AVAILABLE);
    }

    const std::optional<HashedSecret> secret = services.hasher.hash(password);
    if (!secret) {
        return AccountOutcome::failure(AccountError::SECRET_UNAVAILABLE);
    }

    AccountRecord account;
    fill_new_account(account, *account_name, key, secret->hash, secret->salt, now);
    return save(account);
}

AccountResult<AccountRecord> AccountService::authenticate(
    std::string_view email, std::string_view password)
{
    const AccountOutcome account = load(email);
    if (!account) {
        if (*account.error() == AccountError::NOT_FOUND) {
            return AccountOutcome::failure(AccountError::REFUSED);
        }
        return account;
    }

    const AccountRecord& record = *account.value();
    if (record.blocked) {
        return AccountOutcome::failure(AccountError::REFUSED);
    }

    const bool matched = services.hasher.matches(password, record.password_hash);
    if (!matched) {
        return AccountOutcome::failure(AccountError::REFUSED);
    }

    if (!record.email_verified) {
        return AccountOutcome::failure(AccountError::VERIFICATION_PENDING);
    }
    return account;
}

AccountStatus AccountService::record_login_failure(
    std::string_view email, std::string_view host, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        if (no_such_account(*loaded.error())) {
            return done();
        }
        return status_of(loaded);
    }

    AccountRecord account = *loaded.value();
    add_login_failure(account, host, now);
    const AccountOutcome saved = save(account);
    return status_of(saved);
}

AccountStatus AccountService::clear_login_failures(std::string_view email)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return status_of(loaded);
    }

    const AccountRecord& existing = *loaded.value();
    if (!has_login_failures(existing)) {
        return done();
    }

    AccountRecord account = *loaded.value();
    forget_login_failures(account);
    const AccountOutcome saved = save(account);
    return status_of(saved);
}

AccountResult<AccountRecord> AccountService::start_verification(
    std::string_view email, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded || loaded.value()->email_verified) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    if (seconds_until_resend(account.verification_code_sent_at, now) > 0) {
        return AccountOutcome::failure(AccountError::RESEND_TOO_SOON);
    }

    const std::optional<NewCode> code = make_code();
    if (!code) {
        return AccountOutcome::failure(AccountError::SECRET_UNAVAILABLE);
    }

    store_verification_code(account, code->hash, now);
    const AccountOutcome saved = save(account);
    if (!saved) {
        return saved;
    }

    const AccountEmail email_text = verification_email(account.normalized_email, code->digits);
    if (!services.mail.send(account.normalized_email, email_text.subject, email_text.body)) {
        return AccountOutcome::failure(AccountError::DELIVERY_FAILED);
    }
    return saved;
}

AccountResult<std::int64_t> AccountService::verification_resend_wait(
    std::string_view email, std::int64_t now) const
{
    using WaitResult = AccountResult<std::int64_t>;
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return WaitResult::failure(*loaded.error());
    }

    if (loaded.value()->email_verified) {
        return WaitResult::success(0);
    }

    const std::int64_t wait_seconds
        = seconds_until_resend(loaded.value()->verification_code_sent_at, now);
    return WaitResult::success(wait_seconds);
}

AccountResult<AccountRecord> AccountService::confirm_verification(std::string_view email,
    std::string_view typed_code, std::string_view verified_by, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    const auto matches = hash_check(services.hasher);
    const CodeAnswer answer
        = answer_verification_code(account, typed_code, verified_by, now, matches);
    switch (answer) {
    case CodeAnswer::ACCEPTED:
        return save(account);
    case CodeAnswer::ALREADY_VERIFIED:
        return loaded;
    case CodeAnswer::BLANK:
        return AccountOutcome::failure(AccountError::INVALID_INPUT);
    case CodeAnswer::NOT_PENDING:
        return AccountOutcome::failure(AccountError::NO_CODE_PENDING);
    case CodeAnswer::EXPIRED:
        return AccountOutcome::failure(AccountError::CODE_EXPIRED);
    case CodeAnswer::WRONG:
    case CodeAnswer::EXHAUSTED:
        break;
    }

    const AccountOutcome saved = save(account);
    if (!saved) {
        return saved;
    }

    const AccountError refusal = counted_refusal(answer);
    return AccountOutcome::failure(refusal);
}

AccountResult<std::int64_t> AccountService::start_password_reset(
    std::string_view email, std::int64_t now)
{
    using DeadlineResult = AccountResult<std::int64_t>;
    // Every success returns this, never a stored deadline, or the answer would show whether the
    // address has an account.
    const std::int64_t deadline = code_expiry(now);
    const DeadlineResult answered = DeadlineResult::success(deadline);

    const AccountOutcome loaded = load(email);
    if (!loaded) {
        if (no_such_account(*loaded.error())) {
            return answered;
        }
        return DeadlineResult::failure(*loaded.error());
    }

    AccountRecord account = *loaded.value();
    if (seconds_until_resend(account.password_reset_code_sent_at, now) > 0) {
        return answered;
    }

    const std::optional<NewCode> code = make_code();
    if (!code) {
        return DeadlineResult::failure(AccountError::SECRET_UNAVAILABLE);
    }

    store_reset_code(account, code->hash, now);
    const AccountOutcome saved = save(account);
    if (!saved) {
        return DeadlineResult::failure(*saved.error());
    }

    const AccountEmail email_text = password_reset_email(account.normalized_email, code->digits);
    if (!services.mail.send(account.normalized_email, email_text.subject, email_text.body)) {
        return DeadlineResult::failure(AccountError::DELIVERY_FAILED);
    }
    return answered;
}

AccountResult<AccountRecord> AccountService::accept_reset_code(
    std::string_view email, std::string_view typed_code, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        if (no_such_account(*loaded.error())) {
            return AccountOutcome::failure(AccountError::CODE_INVALID);
        }
        return loaded;
    }

    AccountRecord account = *loaded.value();
    const auto matches = hash_check(services.hasher);
    const CodeAnswer answer = answer_reset_code(account, typed_code, now, matches);
    if (answer == CodeAnswer::NOT_PENDING) {
        return AccountOutcome::failure(AccountError::CODE_INVALID);
    }

    if (answer == CodeAnswer::EXPIRED) {
        return AccountOutcome::failure(AccountError::CODE_EXPIRED);
    }

    // A right code is written too, unchanged. Otherwise a store that cannot be written would tell
    // right guesses from wrong ones without counting any.
    const AccountOutcome saved = save(account);
    if (!saved || answer == CodeAnswer::ACCEPTED) {
        return saved;
    }

    const AccountError refusal = counted_refusal(answer);
    return AccountOutcome::failure(refusal);
}

AccountStatus AccountService::check_reset_code(
    std::string_view email, std::string_view typed_code, std::int64_t now)
{
    const AccountOutcome accepted = accept_reset_code(email, typed_code, now);
    return status_of(accepted);
}

AccountResult<AccountRecord> AccountService::complete_password_reset(std::string_view email,
    std::string_view typed_code, std::string_view new_password, std::int64_t now)
{
    const AccountOutcome accepted = accept_reset_code(email, typed_code, now);
    if (!accepted) {
        return accepted;
    }

    // Judged after the code, so a wrong guess at the code is counted whatever password came with
    // it.
    if (check_password(new_password)) {
        return AccountOutcome::failure(AccountError::INVALID_INPUT);
    }

    const std::optional<HashedSecret> secret = services.hasher.hash(new_password);
    if (!secret) {
        return AccountOutcome::failure(AccountError::SECRET_UNAVAILABLE);
    }

    AccountRecord account = *accepted.value();
    finish_password_reset(account, secret->hash, secret->salt, now);
    return save(account);
}

AccountResult<AccountRecord> AccountService::verify_email(
    std::string_view email, std::string_view verified_by, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    mark_email_verified(account, std::string(verified_by), now);
    return save(account);
}

AccountResult<AccountRecord> AccountService::unverify_email(
    std::string_view email, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    mark_email_unverified(account);
    account.updated_at = now;
    return save(account);
}

AccountResult<AccountRecord> AccountService::block_account(
    std::string_view email, std::string_view blocked_by, std::string_view reason, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    mark_blocked(account, std::string(blocked_by), std::string(reason), now);
    return save(account);
}

AccountResult<AccountRecord> AccountService::unblock_account(
    std::string_view email, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    AccountRecord account = *loaded.value();
    mark_unblocked(account);
    account.updated_at = now;
    return save(account);
}

AccountResult<AccountRecord> AccountService::reset_password(std::string_view email,
    std::string_view new_password, std::string_view reset_by, std::int64_t now)
{
    const AccountOutcome loaded = load(email);
    if (!loaded) {
        return loaded;
    }

    if (check_password(new_password)) {
        return AccountOutcome::failure(AccountError::INVALID_INPUT);
    }

    const std::optional<HashedSecret> secret = services.hasher.hash(new_password);
    if (!secret) {
        return AccountOutcome::failure(AccountError::SECRET_UNAVAILABLE);
    }

    AccountRecord account = *loaded.value();
    replace_password(account, secret->hash, secret->salt, std::string(reset_by), now);
    return save(account);
}

} // namespace rots::account_domain
