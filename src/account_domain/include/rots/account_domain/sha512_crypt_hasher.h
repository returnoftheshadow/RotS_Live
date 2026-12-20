#ifndef ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H
#define ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H

#include "rots/account_domain/password_hasher.h"

#include <optional>
#include <string>
#include <string_view>

namespace rots::account_domain {

// Portable SHA-512-crypt ($6$) password hasher compatible with glibc and libxcrypt.
class Sha512CryptHasher final : public PasswordHasher {
public:
    // Hashes secret with a fresh 16-character crypt salt and default 5,000 rounds.
    // Returns std::nullopt if secret exceeds 511 bytes (libxcrypt CRYPT_MAX_PASSPHRASE_SIZE - 1),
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
};

} // namespace rots::account_domain

#endif // ROTS_ACCOUNT_DOMAIN_SHA512_CRYPT_HASHER_H
