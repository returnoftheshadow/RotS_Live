#ifndef ROTS_ACCOUNT_DOMAIN_CODE_ANSWERS_H
#define ROTS_ACCOUNT_DOMAIN_CODE_ANSWERS_H

#include "rots/account_domain/account_changes.h"
#include "rots/account_domain/mailed_code.h"

#include <cstdint>
#include <string>
#include <string_view>

// Judges a typed code against the one an account has pending. Record is any type
// account_changes.h can change. matches(code, code_hash) returns whether the code is the hashed
// one. It is called only when the answer depends on it.
namespace rots::account_domain {

// What became of one typed code. WRONG and EXHAUSTED change the record, so the caller must store
// it even though the answer was refused.
enum class CodeAnswer {
    ACCEPTED, // The typed code matched the pending code.
    ALREADY_VERIFIED, // The address needs no code. Verification only.
    BLANK, // Nothing was typed. Verification only; a blank reset code is WRONG.
    NOT_PENDING, // No code was sent, or it was withdrawn.
    EXPIRED, // The code's acceptance window has elapsed.
    WRONG, // Refused and counted.
    EXHAUSTED // Refused and counted, and the code is withdrawn.
};

// Judges a verification code. ACCEPTED marks the address verified by verified_by.
template <class Record, class Matches>
[[nodiscard]] CodeAnswer answer_verification_code(Record& in_out_record,
    std::string_view typed_code, std::string_view verified_by, std::int64_t now,
    const Matches& matches)
{
    const std::string_view code = trim_code(typed_code);
    if (code.empty()) {
        return CodeAnswer::BLANK;
    }

    if (in_out_record.email_verified) {
        return CodeAnswer::ALREADY_VERIFIED;
    }

    if (!code_pending(
            in_out_record.verification_code_hash, in_out_record.verification_code_expires_at)) {
        return CodeAnswer::NOT_PENDING;
    }

    if (code_expired(in_out_record.verification_code_expires_at, now)) {
        return CodeAnswer::EXPIRED;
    }

    if (!matches(code, in_out_record.verification_code_hash)) {
        if (charge_verification_attempt(in_out_record, now)) {
            return CodeAnswer::EXHAUSTED;
        }
        return CodeAnswer::WRONG;
    }

    mark_email_verified(in_out_record, std::string(verified_by), now);
    return CodeAnswer::ACCEPTED;
}

// Judges a reset code. ACCEPTED changes nothing: the code stays good until finish_password_reset.
template <class Record, class Matches>
[[nodiscard]] CodeAnswer answer_reset_code(
    Record& in_out_record, std::string_view typed_code, std::int64_t now, const Matches& matches)
{
    if (!code_pending(
            in_out_record.password_reset_code_hash, in_out_record.password_reset_code_expires_at)) {
        return CodeAnswer::NOT_PENDING;
    }

    if (code_expired(in_out_record.password_reset_code_expires_at, now)) {
        return CodeAnswer::EXPIRED;
    }

    const std::string_view code = trim_code(typed_code);
    bool matched = false;
    if (!code.empty()) {
        matched = matches(code, in_out_record.password_reset_code_hash);
    }

    if (!matched) {
        if (charge_reset_attempt(in_out_record, now)) {
            return CodeAnswer::EXHAUSTED;
        }
        return CodeAnswer::WRONG;
    }
    return CodeAnswer::ACCEPTED;
}

} // namespace rots::account_domain

#endif
