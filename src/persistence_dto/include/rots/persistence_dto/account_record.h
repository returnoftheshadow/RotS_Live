#pragma once

#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/color_settings.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// Account identity and ordered roster, independent of on-disk paths.
struct AccountRecord {
    // Relative references carried for format compatibility, never used as trusted paths.
    struct Link {
        std::string character_name; // Roster member.
        std::string character_path; // Player record.
        std::string object_path; // Inventory record.
        std::string exploits_path; // Exploit history.
        std::string source_element { }; // Exact source token for matching edits within this document.
    };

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
    std::vector<Link> character_links; // Ordered roster references.
    bool preferences_present = false; // Distinguishes an unseeded account.
    ColorSettings colors; // Account-wide display preferences.
    std::string email_verified_by; // Verification actor.
    std::int64_t email_verified_at = 0; // Confirmation timestamp.
    std::string verification_code_hash; // Pending challenge verifier.
    std::int64_t verification_code_sent_at = 0; // Challenge issue time.
    std::int64_t verification_code_expires_at = 0; // Challenge expiry time.
    std::int32_t verification_attempt_count = 0; // Attempts on this challenge.
    std::int64_t verification_last_attempt_at = 0; // Latest attempt.
    std::string block_reason; // Recorded restriction.
    std::string blocked_by; // Restricting actor.
    std::int64_t blocked_at = 0; // Restriction time.
    std::int64_t created_at = 0; // Registration time.
    std::int64_t updated_at = 0; // Latest account write.
    std::int64_t password_reset_at = 0; // Last successful reset.
    std::string password_reset_by; // Reset actor.
    std::int32_t failed_login_count = 0; // Consecutive failures.
    std::int64_t failed_login_last_at = 0; // Most recent failure.
    std::string failed_login_last_host; // Source recorded on the last failure.
    std::string password_reset_code_hash; // Reset challenge verifier.
    std::int64_t password_reset_code_sent_at = 0; // Reset issue time.
    std::int64_t password_reset_code_expires_at = 0; // Reset expiry.
    std::int32_t password_reset_attempt_count = 0; // Reset retries.
    std::string source_json; // Original bytes for lossless saves and localized edits.
};

} // namespace rots::persistence_dto
