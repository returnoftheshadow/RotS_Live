#ifndef ACCOUNT_MANAGEMENT_TYPES_H
#define ACCOUNT_MANAGEMENT_TYPES_H

#include "color.h"
#include "db.h"
#include "rots/account_domain/identity_rules.h"
#include "rots/account_domain/mailed_code.h"
#include "structs.h"

#include <string>
#include <vector>

namespace account {

// Sort order for the account character roster. Declared here rather than in account_management.h
// so both identity and presentation headers can share the enum without circular includes.
enum class RosterSort {
    // Insertion order in AccountData::characters (default when no sort is chosen).
    Account,
    // Alphabetical by character name.
    Name,
    // Ordered by character level.
    Level,
    // Ordered by character race.
    Race,
    // Ordered by faction side derived from race.
    Side,
};

// Profession filter for the account character roster.
enum class RosterFilter {
    // Include all characters.
    None,
    // Filter to warrior characters.
    Warrior,
    // Filter to ranger characters.
    Ranger,
    // Filter to mystic characters.
    Mystic,
    // Filter to mage characters.
    Mage,
};

// Current JSON schema version written to AccountData and CharacterMigrationData files.
static constexpr int ACCOUNT_SCHEMA_VERSION = 1;
// Minimum length accepted for an account password.
static constexpr int MIN_PASSWORD_LENGTH = rots::account_domain::MIN_PASSWORD_LENGTH;
// Minimum length of an account's internal name (from email local part; not typed at login).
static constexpr int MIN_ACCOUNT_NAME_LENGTH = rots::account_domain::MIN_ACCOUNT_NAME_LENGTH;
// Maximum length of an account's internal name (from email local part; not typed at login).
static constexpr int MAX_ACCOUNT_NAME_LENGTH = rots::account_domain::MAX_ACCOUNT_NAME_LENGTH;
// Maximum permitted email length (nothing else bounds it). Character files live at
// "<root>/accounts/<bucket>/<email>/<name>.character.json", which must fit in
// player_index_element::ch_file[160] alongside MAX_NAME_LENGTH (12); 100 leaves headroom.
// Pinned by DbLoader.TheLongestPermittedEmailAndCharacterNameStillFitThePlayerIndexField.
static constexpr int MAX_EMAIL_LENGTH = rots::account_domain::MAX_EMAIL_LENGTH;
// Lifetime of an issued email-verification code, in seconds.
static constexpr long EMAIL_VERIFICATION_WINDOW_SECONDS
    = rots::account_domain::CODE_LIFETIME_SECONDS;
// Minimum delay between email-verification code resends, in seconds.
static constexpr long EMAIL_VERIFICATION_RESEND_COOLDOWN_SECONDS
    = rots::account_domain::CODE_RESEND_COOLDOWN_SECONDS;
// Maximum failed attempts allowed per issued email-verification code.
static constexpr int MAX_EMAIL_VERIFICATION_ATTEMPTS = rots::account_domain::MAX_CODE_ATTEMPTS;
// Maximum recorded host length for failed logins; matches descriptor_data::host width in structs.h.
static constexpr int MAX_FAILED_LOGIN_HOST_LENGTH = rots::account_domain::MAX_LOGIN_HOST_LENGTH;
// Password-reset timing and retry limits mirror the email-verification policy above.
static constexpr long PASSWORD_RESET_WINDOW_SECONDS = EMAIL_VERIFICATION_WINDOW_SECONDS;
static constexpr long PASSWORD_RESET_RESEND_COOLDOWN_SECONDS = EMAIL_VERIFICATION_RESEND_COOLDOWN_SECONDS;
static constexpr int MAX_PASSWORD_RESET_ATTEMPTS = MAX_EMAIL_VERIFICATION_ATTEMPTS;

// Account-wide display and audio preferences shared by every character on the account.
struct AccountPreferences {
    // True once stored preferences exist; false signals seeding from the next character that plays.
    bool present = false;
    // Bitmask of account-level preference flags (masked by PPC_PRF_MASK).
    long preference_flags = 0;
    // Legacy ANSI color code slots indexed by MAX_COLOR_FIELDS.
    char colors[MAX_COLOR_FIELDS] = {};
    // Extended color slot definitions paired with `colors`.
    color_slot_data color_settings[MAX_COLOR_FIELDS] = {};
};

// Serialized account record stored on disk under accounts/<bucket>/<email>/.
struct AccountData {
    // On-disk file paths associated with one linked character.
    struct CharacterLinkReference {
        // Linked character's name.
        std::string character_name;
        // Path to the character JSON file.
        std::string character_path;
        // Path to the character's equipment/object save file.
        std::string object_path;
        // Path to the character's exploits file.
        std::string exploits_path;
    };

    // On-disk JSON schema version (ACCOUNT_SCHEMA_VERSION).
    int version = ACCOUNT_SCHEMA_VERSION;
    // Normalized internal account name (keys legacy flat files and admin lookups; players log in
    // by email).
    std::string account_name;
    // Normalized email address that keys this account record on disk.
    std::string normalized_email;
    // Encoded password hash.
    std::string password_hash;
    // Per-account salt used to derive `password_hash`.
    std::string password_salt;
    // Linked character names in insertion order.
    std::vector<std::string> characters;
    // Per-character file path references for linked characters.
    std::vector<CharacterLinkReference> character_links;
    // Persisted roster sort preference: "" (insertion order), "name", "level", "race", or "side".
    std::string roster_sort;
    // Account-wide player preferred config shared across linked characters.
    AccountPreferences preferences;
    // True once the account's email address has been verified.
    bool email_verified = false;
    // Actor or method that verified the email (empty when unverified).
    std::string email_verified_by;
    // Unix timestamp when the email was verified, or 0.
    long email_verified_at = 0;
    // Hash of the active email-verification code, if any.
    std::string verification_code_hash;
    // Unix timestamp when the active verification code was sent, or 0.
    long verification_code_sent_at = 0;
    // Unix timestamp when the active verification code expires, or 0.
    long verification_code_expires_at = 0;
    // Failed attempts against the current verification code.
    int verification_attempt_count = 0;
    // Unix timestamp of the most recent verification attempt, or 0.
    long verification_last_attempt_at = 0;
    // True when login is blocked for this account.
    bool blocked = false;
    // Human-readable reason recorded when the account was blocked.
    std::string block_reason;
    // Immortal or system actor who blocked the account.
    std::string blocked_by;
    // Unix timestamp when the account was blocked, or 0.
    long blocked_at = 0;
    // Unix timestamp when this account record was created, or 0.
    long created_at = 0;
    // Unix timestamp when this account record was last updated, or 0.
    long updated_at = 0;
    // Unix timestamp of the most recent password reset, or 0.
    long password_reset_at = 0;
    // Actor who performed the most recent password reset.
    std::string password_reset_by;
    // Consecutive failed login attempts since the last successful login.
    int failed_login_count = 0;
    // Unix timestamp of the most recent failed login attempt, or 0.
    long failed_login_last_at = 0;
    // Hostname of the most recent failed login (capped at MAX_FAILED_LOGIN_HOST_LENGTH).
    std::string failed_login_last_host;
    // Hash of the active password-reset code, if any.
    std::string password_reset_code_hash;
    // Unix timestamp when the active password-reset code was sent, or 0.
    long password_reset_code_sent_at = 0;
    // Unix timestamp when the active password-reset code expires, or 0.
    long password_reset_code_expires_at = 0;
    // Failed attempts against the current password-reset code.
    int password_reset_attempt_count = 0;
};

// Raw byte snapshot of one legacy character asset file archived during migration.
struct LegacyAssetSnapshot {
    // Original legacy file path the bytes were read from.
    std::string source_path;
    // Serialization encoding of `content` (currently "hex").
    std::string encoding;
    // Encoded bytes of the legacy file.
    std::string content;
    // True when the legacy source file existed and was captured.
    bool present = false;
};

// Migration record archiving a character's legacy files when converted into account storage.
struct CharacterMigrationData {
    // On-disk JSON schema version (ACCOUNT_SCHEMA_VERSION).
    int version = ACCOUNT_SCHEMA_VERSION;
    // Account name the character was migrated into.
    std::string account_name;
    // Name of the migrated character.
    std::string character_name;
    // Unix timestamp when migration ran, or 0.
    long migrated_at = 0;
    // Snapshot of the legacy binary player file.
    LegacyAssetSnapshot player_file;
    // Snapshot of the legacy equipment/object file.
    LegacyAssetSnapshot object_file;
    // Snapshot of the legacy exploits file.
    LegacyAssetSnapshot exploits_file;
};

} // namespace account

#endif
