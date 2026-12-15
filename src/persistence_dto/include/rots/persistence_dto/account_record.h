#pragma once

#include "rots/bit_flags/bit_flags.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Account identity and ordered roster, independent of on-disk paths.
struct AccountRecord {
    std::uint32_t schema_version = 1; // Account JSON revision.
    std::string account_name; // Normalized internal identity.
    std::string normalized_email; // Login and lookup key.
    std::string password_hash; // Encoded verifier, never plaintext.
    std::string password_salt; // Salt for the stored verifier.
    std::vector<std::string> characters; // Names in insertion order.
    std::string roster_sort; // Empty retains insertion order.
    std::string last_played_character; // Empty before the first successful login.
    bit_flags::BitFlags preference_flags = 0; // Shared player configuration.
    bool email_verified = false; // Verification state before admission.
    bool blocked = false; // Account-wide login restriction.
};

} // namespace rots::persistence_dto
