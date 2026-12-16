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

        // Saved file names of the character's player, inventory and exploit records.
        std::string character_path;
        std::string object_path;
        std::string exploits_path;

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

    // Who or what confirmed the address, and when (Unix seconds); empty and 0 until then.
    std::string email_verified_by;
    std::int64_t email_verified_at = 0;

    // Hash of the pending email code, and when it was sent and expires (Unix seconds, 0 for none).
    std::string verification_code_hash;
    std::int64_t verification_code_sent_at = 0;
    std::int64_t verification_code_expires_at = 0;

    // Failed tries on the latest email code, and when the last one was made (Unix seconds).
    std::int32_t verification_attempt_count = 0;
    std::int64_t verification_last_attempt_at = 0;

    // Why the account is blocked, by whom and since when (Unix seconds); empty and 0 if it is not.
    std::string block_reason;
    std::string blocked_by;
    std::int64_t blocked_at = 0;

    // When the record was created and last updated, in Unix seconds.
    std::int64_t created_at = 0;
    std::int64_t updated_at = 0;

    // When the password was last reset (Unix seconds, 0 if never) and who or what reset it.
    std::int64_t password_reset_at = 0;
    std::string password_reset_by;

    // Failed logins since the last success, and the time (Unix seconds) and host of the latest.
    std::int32_t failed_login_count = 0;
    std::int64_t failed_login_last_at = 0;
    std::string failed_login_last_host;

    // The password-reset code: its hash, sent and expiry times (Unix seconds) and failed tries.
    std::string password_reset_code_hash;
    std::int64_t password_reset_code_sent_at = 0;
    std::int64_t password_reset_code_expires_at = 0;
    std::int32_t password_reset_attempt_count = 0;

    std::string source_json; // The whole document as read; empty for a new record.
};

} // namespace rots::persistence_dto

#endif
