#include "rots/account_domain/mailed_code.h"

#include <cstddef>

namespace rots::account_domain {
namespace {
    // ASCII whitespace characters trimmed from typed codes.
    constexpr std::string_view WHITESPACE = " \t\n\v\f\r";
} // namespace

std::int64_t code_expiry(std::int64_t sent_at)
{
    return sent_at + CODE_LIFETIME_SECONDS;
}

std::int64_t seconds_until_resend(std::int64_t last_sent_at, std::int64_t now)
{
    const std::int64_t resend_at = last_sent_at + CODE_RESEND_COOLDOWN_SECONDS;
    if (last_sent_at == 0 || now >= resend_at) {
        return 0;
    }
    return resend_at - now;
}

bool code_pending(std::string_view code_hash, std::int64_t expires_at)
{
    return !code_hash.empty() && expires_at != 0;
}

bool code_expired(std::int64_t expires_at, std::int64_t now)
{
    return now > expires_at;
}

bool code_exhausted(int wrong_answers)
{
    return wrong_answers >= MAX_CODE_ATTEMPTS;
}

std::string_view trim_code(std::string_view typed_code)
{
    const std::size_t first = typed_code.find_first_not_of(WHITESPACE);
    if (first == typed_code.npos) {
        return { };
    }

    const std::size_t last = typed_code.find_last_not_of(WHITESPACE);
    return typed_code.substr(first, last - first + 1);
}

} // namespace rots::account_domain
