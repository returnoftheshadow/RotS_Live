#ifndef ROTS_ACCOUNT_DOMAIN_ACCOUNT_CHANGES_H
#define ROTS_ACCOUNT_DOMAIN_ACCOUNT_CHANGES_H

#include "rots/account_domain/identity_rules.h"
#include "rots/account_domain/mailed_code.h"

#include <cstdint>
#include <string_view>

// The field changes that make up each account operation. They are templates because the server's
// AccountData and persistence_dto::AccountRecord share these field names. Times are Unix seconds.
// A change that leaves updated_at alone says so.
namespace rots::account_domain {

// Fills an empty record for a registration. The name and address must already be normalized.
template <class Record>
void fill_new_account(Record& out_record, std::string_view account_name,
    std::string_view normalized_email, std::string_view password_hash,
    std::string_view password_salt, std::int64_t now)
{
    out_record.account_name = account_name;
    out_record.normalized_email = normalized_email;
    out_record.password_hash = password_hash;
    out_record.password_salt = password_salt;
    out_record.created_at = now;
    out_record.updated_at = now;
}

// Replaces the pending verification code and starts its window with no wrong answers.
template <class Record>
void store_verification_code(Record& in_out_record, std::string_view code_hash, std::int64_t now)
{
    in_out_record.verification_code_hash = code_hash;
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
void mark_email_verified(Record& in_out_record, std::string_view verified_by, std::int64_t now)
{
    in_out_record.email_verified = true;
    in_out_record.email_verified_by = verified_by;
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
    Record& in_out_record, std::string_view blocked_by, std::string_view reason, std::int64_t now)
{
    in_out_record.blocked = true;
    in_out_record.blocked_by = blocked_by;
    in_out_record.block_reason = reason;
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
void replace_password(Record& in_out_record, std::string_view password_hash,
    std::string_view password_salt, std::string_view reset_by, std::int64_t now)
{
    in_out_record.password_hash = password_hash;
    in_out_record.password_salt = password_salt;
    in_out_record.password_reset_by = reset_by;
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
void store_reset_code(Record& in_out_record, std::string_view code_hash, std::int64_t now)
{
    in_out_record.password_reset_code_hash = code_hash;
    in_out_record.password_reset_code_sent_at = now;
    in_out_record.password_reset_code_expires_at = code_expiry(now);
    in_out_record.password_reset_attempt_count = 0;
    in_out_record.updated_at = now;
}

// Counts one wrong reset code. Returns true when that withdraws the code. The sent time stays, so
// the resend cooldown still applies.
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

// Replaces the password of a player who answered the reset code. Withdraws the code, and confirms
// the address if it was not, because the code reached it. Forgets the failed logins, which were
// the player's own.
template <class Record>
void finish_password_reset(Record& in_out_record, std::string_view password_hash,
    std::string_view password_salt, std::int64_t now)
{
    constexpr std::string_view reset_actor = "forgot-password";
    replace_password(in_out_record, password_hash, password_salt, reset_actor, now);
    in_out_record.password_reset_code_hash.clear();
    in_out_record.password_reset_code_sent_at = 0;
    in_out_record.password_reset_code_expires_at = 0;
    in_out_record.password_reset_attempt_count = 0;
    if (!in_out_record.email_verified) {
        mark_email_verified(in_out_record, reset_actor, now);
    }
    forget_login_failures(in_out_record);
}

} // namespace rots::account_domain

#endif
