#ifndef ROTS_ACCOUNT_DOMAIN_PASSWORD_HASHER_H
#define ROTS_ACCOUNT_DOMAIN_PASSWORD_HASHER_H

#include <optional>
#include <string>
#include <string_view>

namespace rots::account_domain {

// A password or mailed code as it is stored, never as typed.
struct HashedSecret {
    std::string hash; // Encoded verifier. It names its own algorithm and salt.
    std::string salt; // The salt alone, which the account record also keeps.
};

// Turns passwords and mailed codes into verifiers and checks them.
//
// A secret may hold any bytes; the service's caller bounds its length. One with a NUL byte must
// fail to hash and match nothing, because a hash of only the part before it would accept every
// secret that starts the same.
class PasswordHasher {
public:
    virtual ~PasswordHasher() = default;
    // Hashes secret with a fresh salt. Returns nothing when no salt or hash could be made.
    [[nodiscard]] virtual std::optional<HashedSecret> hash(std::string_view secret) = 0;
    // True when stored_hash was made from secret. An empty or malformed hash matches nothing.
    [[nodiscard]] virtual bool matches(std::string_view secret, std::string_view stored_hash) = 0;
};

} // namespace rots::account_domain

#endif
