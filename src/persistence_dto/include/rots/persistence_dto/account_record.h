#ifndef ROTS_PERSISTENCE_DTO_ACCOUNT_RECORD_H
#define ROTS_PERSISTENCE_DTO_ACCOUNT_RECORD_H

#include "rots/bit_flags/bit_flags.h"
#include "rots/persistence_dto/color_settings.h"
#include <cstdint>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One saved account: login identity, credentials, character roster and shared preferences.
struct AccountRecord {
    // One roster character's saved file names, relative to the account; untrusted until checked.
    struct Link {
        std::string character_name; // Normalized roster name these files belong to.
        std::string character_path; // Saved filename of the character's player record.
        std::string object_path; // Saved filename of the character's inventory record.
        std::string exploits_path; // Saved filename of the character's exploit history record.
        std::string source_element { }; // This element's JSON as read; empty for a new one.
    };

    std::uint32_t schema_version = 1; // Account JSON revision.
    std::string account_name; // Normalized internal identity.
    std::string normalized_email; // Login and lookup key.
    std::string password_hash; // Encoded verifier, never plaintext.
    std::string password_salt; // Salt for the stored verifier.
    std::vector<std::string> characters; // Names in insertion order.
    std::string roster_sort; // "" for insertion order, or name, level, race or side.
    std::string last_played_character; // Empty before the first successful login.
    bit_flags::BitFlags preference_flags = 0; // PRF_* bits the account's characters share.
    bool email_verified = false; // True once the login address has been confirmed.
    bool blocked = false; // True while every login to the account is refused.
    std::vector<Link> character_links; // File references for the roster names.
    bool preferences_present = false; // False until a character's preferences seed the account.
    ColorSettings colors; // Account-wide display preferences.
    std::string email_verified_by; // Actor or system that confirmed the email; empty until verified.
    std::int64_t email_verified_at = 0; // Unix seconds when email was confirmed; 0 until verified.
    std::string verification_code_hash; // Hash of the pending email code; empty when none is active.
    std::int64_t verification_code_sent_at = 0; // Unix seconds when the email code was sent; 0 for none.
    std::int64_t verification_code_expires_at = 0; // Unix seconds when the email code expires; 0 for none.
    std::int32_t verification_attempt_count = 0; // Failed tries against the latest email code.
    std::int64_t verification_last_attempt_at = 0; // Unix seconds of the latest email code attempt; 0 for none.
    std::string block_reason; // Explanation for blocking the account; empty when unblocked.
    std::string blocked_by; // Staff member or system that blocked the account; empty when unblocked.
    std::int64_t blocked_at = 0; // Unix seconds when the account was blocked; 0 when unblocked.
    std::int64_t created_at = 0; // Unix seconds when the account record was created.
    std::int64_t updated_at = 0; // Unix seconds when the account record was last updated.
    std::int64_t password_reset_at = 0; // Unix seconds of the last password reset; 0 if never reset.
    std::string password_reset_by; // Actor or system that last reset the password; empty if never.
    std::int32_t failed_login_count = 0; // Consecutive failed logins since the last success.
    std::int64_t failed_login_last_at = 0; // Unix seconds of the latest failed login; 0 for none.
    std::string failed_login_last_host; // Remote host address of the latest failed login; empty for none.
    std::string password_reset_code_hash; // Hash of the pending password-reset code; empty when none.
    std::int64_t password_reset_code_sent_at = 0; // Unix seconds when the reset code was sent; 0 for none.
    std::int64_t password_reset_code_expires_at = 0; // Unix seconds when the reset code expires; 0 for none.
    std::int32_t password_reset_attempt_count = 0; // Failed tries against the pending reset code.
    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
