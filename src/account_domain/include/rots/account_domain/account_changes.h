#ifndef ROTS_ACCOUNT_DOMAIN_ACCOUNT_CHANGES_H
#define ROTS_ACCOUNT_DOMAIN_ACCOUNT_CHANGES_H

#include "rots/account_domain/identity_rules.h"
#include "rots/account_domain/mailed_code.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The field changes that make up each account operation. Record is persistence_dto::AccountRecord
// or a type with the same field names. Times are Unix seconds. A change that leaves updated_at
// alone says so.
//
// Stored texts are taken by value, so a caller may pass a field of the same record.
namespace rots::account_domain {

// Fills an empty record for a registration. The name and address must already be normalized.
template <class Record>
void fill_new_account(Record& out_record, std::string account_name, std::string normalized_email,
    std::string password_hash, std::string password_salt, std::int64_t now)
{
    out_record.account_name = std::move(account_name);
    out_record.normalized_email = std::move(normalized_email);
    out_record.password_hash = std::move(password_hash);
    out_record.password_salt = std::move(password_salt);
    out_record.created_at = now;
    out_record.updated_at = now;
}

// Replaces the pending verification code and starts its window with no wrong answers.
template <class Record>
void store_verification_code(Record& in_out_record, std::string code_hash, std::int64_t now)
{
    in_out_record.verification_code_hash = std::move(code_hash);
    in_out_record.verification_code_sent_at = now;
    in_out_record.verification_code_expires_at = code_expiry(now);
    in_out_record.verification_attempt_count = 0;
    in_out_record.verification_last_attempt_at = 0;
    in_out_record.updated_at = now;
}

// Counts one wrong verification code. Returns true when that withdraws the code. The sent time
// stays, so the resend cooldown still applies.
template <class Record>
[[nodiscard]] bool charge_verification_attempt(Record& in_out_record, std::int64_t now)
{
    ++in_out_record.verification_attempt_count;
    in_out_record.verification_last_attempt_at = now;
    in_out_record.updated_at = now;
    if (!code_exhausted(in_out_record.verification_attempt_count)) {
        return false;
    }

    in_out_record.verification_code_hash.clear();
    in_out_record.verification_code_expires_at = 0;
    return true;
}

// Forgets the verification code and everything counted against it. Leaves updated_at alone.
template <class Record>
void clear_verification_code(Record& in_out_record)
{
    in_out_record.verification_code_hash.clear();
    in_out_record.verification_code_sent_at = 0;
    in_out_record.verification_code_expires_at = 0;
    in_out_record.verification_attempt_count = 0;
    in_out_record.verification_last_attempt_at = 0;
}

// Marks the address confirmed by verified_by and withdraws any pending code.
template <class Record>
void mark_email_verified(Record& in_out_record, std::string verified_by, std::int64_t now)
{
    in_out_record.email_verified = true;
    in_out_record.email_verified_by = std::move(verified_by);
    in_out_record.email_verified_at = now;
    clear_verification_code(in_out_record);
    in_out_record.updated_at = now;
}

// Marks the address unconfirmed and withdraws any pending code. Leaves updated_at alone.
template <class Record>
void mark_email_unverified(Record& in_out_record)
{
    in_out_record.email_verified = false;
    in_out_record.email_verified_by.clear();
    in_out_record.email_verified_at = 0;
    clear_verification_code(in_out_record);
}

// Refuses every later login, recording who asked for it and why.
template <class Record>
void mark_blocked(
    Record& in_out_record, std::string blocked_by, std::string reason, std::int64_t now)
{
    in_out_record.blocked = true;
    in_out_record.blocked_by = std::move(blocked_by);
    in_out_record.block_reason = std::move(reason);
    in_out_record.blocked_at = now;
    in_out_record.updated_at = now;
}

// Allows logins again and forgets the block. Leaves updated_at alone.
template <class Record>
void mark_unblocked(Record& in_out_record)
{
    in_out_record.blocked = false;
    in_out_record.blocked_by.clear();
    in_out_record.block_reason.clear();
    in_out_record.blocked_at = 0;
}

// Replaces the password, recording who or what reset it.
template <class Record>
void replace_password(Record& in_out_record, std::string password_hash, std::string password_salt,
    std::string reset_by, std::int64_t now)
{
    in_out_record.password_hash = std::move(password_hash);
    in_out_record.password_salt = std::move(password_salt);
    in_out_record.password_reset_by = std::move(reset_by);
    in_out_record.password_reset_at = now;
    in_out_record.updated_at = now;
}

// Counts one failed login from host. Leaves updated_at alone.
template <class Record>
void add_login_failure(Record& in_out_record, std::string_view host, std::int64_t now)
{
    ++in_out_record.failed_login_count;
    in_out_record.failed_login_last_at = now;
    in_out_record.failed_login_last_host = printable_login_host(host);
}

// True when any trace of a failed login is recorded.
template <class Record>
[[nodiscard]] bool has_login_failures(const Record& record)
{
    return record.failed_login_count != 0 || record.failed_login_last_at != 0
        || !record.failed_login_last_host.empty();
}

// Forgets every failed login. Leaves updated_at alone.
template <class Record>
void forget_login_failures(Record& in_out_record)
{
    in_out_record.failed_login_count = 0;
    in_out_record.failed_login_last_at = 0;
    in_out_record.failed_login_last_host.clear();
}

// Replaces the pending reset code and starts its window with no wrong answers.
template <class Record>
void store_reset_code(Record& in_out_record, std::string code_hash, std::int64_t now)
{
    in_out_record.password_reset_code_hash = std::move(code_hash);
    in_out_record.password_reset_code_sent_at = now;
    in_out_record.password_reset_code_expires_at = code_expiry(now);
    in_out_record.password_reset_attempt_count = 0;
    in_out_record.updated_at = now;
}

// Counts one wrong reset code, as charge_verification_attempt does for a verification code.
template <class Record>
[[nodiscard]] bool charge_reset_attempt(Record& in_out_record, std::int64_t now)
{
    ++in_out_record.password_reset_attempt_count;
    in_out_record.updated_at = now;
    if (!code_exhausted(in_out_record.password_reset_attempt_count)) {
        return false;
    }

    in_out_record.password_reset_code_hash.clear();
    in_out_record.password_reset_code_expires_at = 0;
    return true;
}

// Replaces the password of a player who answered the reset code. Withdraws the code, forgets the
// failed logins, and confirms the address if it was not, because the code reached it.
template <class Record>
void finish_password_reset(Record& in_out_record, std::string password_hash,
    std::string password_salt, std::int64_t now)
{
    constexpr const char* RESET_ACTOR = "forgot-password";
    replace_password(
        in_out_record, std::move(password_hash), std::move(password_salt), RESET_ACTOR, now);
    in_out_record.password_reset_code_hash.clear();
    in_out_record.password_reset_code_sent_at = 0;
    in_out_record.password_reset_code_expires_at = 0;
    in_out_record.password_reset_attempt_count = 0;
    if (!in_out_record.email_verified) {
        mark_email_verified(in_out_record, RESET_ACTOR, now);
    }
    forget_login_failures(in_out_record);
}

} // namespace rots::account_domain

#endif
