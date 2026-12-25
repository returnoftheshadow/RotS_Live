#ifndef ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H
#define ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H

#include "rots/account_domain/password_hasher.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rots::account_domain {

// Portable SHA-512-crypt ($6$) password hasher compatible with glibc and libxcrypt. It is for the
// offline tool only: the live server hashes with the system's crypt().
class Sha512CryptHasher final : public PasswordHasher {
public:
    // Rounds a verifier uses when it names none.
    static constexpr std::uint32_t DEFAULT_ROUNDS = 5'000;

    // Makes verifiers with this many rounds; more cost an attacker, and each check, more time.
    explicit Sha512CryptHasher(std::uint32_t rounds = DEFAULT_ROUNDS)
        : hash_rounds(rounds)
    {
    }

    // Hashes secret with a fresh 16-character crypt salt and the configured round count.
    // Returns std::nullopt if rounds is outside 1000..1000000, secret exceeds 511 bytes or
    // contains NUL, or salt generation fails.
    [[nodiscard]] std::optional<HashedSecret> hash(std::string_view secret) override;

    // Verifies secret against a canonical stored $6$ verifier (default 5,000 rounds or explicit
    // rounds=1000..1000000 without leading zeros). Returns false on mismatch, malformed hash,
    // NUL byte, or secret exceeding 511 bytes.
    [[nodiscard]] bool matches(std::string_view secret, std::string_view stored_hash) override;

    // Computes a deterministic $6$ verifier for an explicit salt spec ("$6$..." or raw salt).
    // Accepts spec-clamped rounds up to 999,999,999 for reference test vectors; callers verifying
    // untrusted stored hashes must use matches() instead. Returns std::nullopt on invalid salt or
    // rounds, NUL byte, or secret exceeding 511 bytes.
    [[nodiscard]] static std::optional<std::string>
    compute_verifier(std::string_view secret, std::string_view salt_spec);

private:
    std::uint32_t hash_rounds; // Rounds for new verifiers; matches() takes its own from the hash.
};

} // namespace rots::account_domain

#endif // ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H
