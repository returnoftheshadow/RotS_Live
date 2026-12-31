#ifndef ROTS_ACCOUNT_DOMAIN_SECRET_SOURCE_H
#define ROTS_ACCOUNT_DOMAIN_SECRET_SOURCE_H

#include <optional>
#include <string>

namespace rots::account_domain {

// Supplies the codes mailed to players.
class SecretSource {
public:
    virtual ~SecretSource() = default;
    // Returns six decimal digits drawn from a cryptographic random source, or nothing when the
    // source fails.
    [[nodiscard]] virtual std::optional<std::string> six_digit_code() = 0;
};

} // namespace rots::account_domain

#endif
