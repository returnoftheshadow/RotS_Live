#ifndef ROTS_ACCOUNT_DOMAIN_MAILED_CODE_H
#define ROTS_ACCOUNT_DOMAIN_MAILED_CODE_H

#include <cstdint>
#include <string_view>

// Limits on the codes mailed to an account's address. One policy covers email verification and
// password reset. Times are Unix seconds, and 0 means none.
namespace rots::account_domain {

// Duration in seconds that a mailed code remains valid.
inline constexpr std::int64_t CODE_LIFETIME_SECONDS = 15 * 60;
// Shortest time between two codes sent to one address.
inline constexpr std::int64_t CODE_RESEND_COOLDOWN_SECONDS = 60;
inline constexpr int MAX_CODE_ATTEMPTS = 5; // The wrong answer that withdraws a code.

// Returns the last second at which a code sent at sent_at is accepted.
[[nodiscard]] std::int64_t code_expiry(std::int64_t sent_at);

// Returns how many seconds must pass before another code may be sent, or 0 when one may be sent
// now. last_sent_at is when the latest code was sent.
[[nodiscard]] std::int64_t seconds_until_resend(std::int64_t last_sent_at, std::int64_t now);

// True when a code is stored and not withdrawn. It may have expired: see code_expired.
[[nodiscard]] bool code_pending(std::string_view code_hash, std::int64_t expires_at);

// True once expires_at has passed. The code is still good in that second.
[[nodiscard]] bool code_expired(std::int64_t expires_at, std::int64_t now);

// True when wrong_answers is enough to withdraw the code.
[[nodiscard]] bool code_exhausted(int wrong_answers);

// Returns typed_code without surrounding whitespace, as a view into the same characters.
[[nodiscard]] std::string_view trim_code(std::string_view typed_code);

} // namespace rots::account_domain

#endif
