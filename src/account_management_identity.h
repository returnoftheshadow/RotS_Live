#ifndef ACCOUNT_MANAGEMENT_IDENTITY_H
#define ACCOUNT_MANAGEMENT_IDENTITY_H

#include "account_management_types.h"

namespace account {

// Trims surrounding ASCII whitespace and lowercases account_name.
std::string normalize_account_name(const std::string& account_name);

// Trims surrounding ASCII whitespace and lowercases email.
std::string normalize_email(const std::string& email);

// Validates that normalized account_name is 3-20 characters of ASCII letters, digits, '-', or '_'.
bool is_valid_account_name(const std::string& account_name, std::string* error_message = nullptr);

// Validates that normalized character_name is 1-20 chars of ASCII letters, digits, '-', or '_'.
// Allows names shorter than 3 characters so existing legacy characters can still be linked.
bool is_valid_character_name(const std::string& character_name, std::string* error_message = nullptr);

// Validates normalized email syntax, allowed characters, and MAX_EMAIL_LENGTH limit.
bool is_valid_email(const std::string& email, std::string* error_message = nullptr);

// Validates password length (>= MIN_PASSWORD_LENGTH) and uppercase, lowercase, and digit rules.
bool is_valid_password(const std::string& password, std::string* error_message = nullptr);

// Validates password and writes its SHA-512 crypt hash and salt into *password_hash and
// *password_salt. Returns false if either output pointer is null or generation fails.
bool generate_password_credentials(const std::string& password, std::string* password_hash, std::string* password_salt, std::string* error_message = nullptr);

// Returns true if password matches the crypt-formatted password_hash.
bool verify_password(const std::string& password, const std::string& password_hash);

// Populates *account with normalized name/email, hashed password, and creation timestamps.
// Returns false if account is null or validation/hashing fails.
bool initialize_new_account(const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// Appends normalized character_name to account and syncs character_links. Returns false if account
// is null, character_name is empty, or the character is already linked.
bool add_character_to_account(AccountData* account, const std::string& character_name, std::string* error_message = nullptr);

// Returns true if character_name (case-insensitive) is present in account.characters.
bool account_has_character(const AccountData& account, const std::string& character_name);

// Resolves character_name as either a 1-based row number (against sort + filter) or a character
// name (ignoring filter, respecting sort and display cap) into *normalized_character_name.
bool select_linked_character(const std::string& root_directory, const AccountData& account,
    const std::string& character_name, RosterSort sort, RosterFilter filter,
    std::string* normalized_character_name, std::string* error_message = nullptr);

// Generates a 6-digit verification code into *verification_code, stores its hash and expiry on
// account, and resets verification attempt counters. Returns false on null pointers or error.
bool prepare_email_verification_code(AccountData* account, long sent_at, std::string* verification_code, std::string* error_message = nullptr);

// Checks verification_code against account's pending hash. Increments attempts on mismatch
// (clearing the code at MAX_EMAIL_VERIFICATION_ATTEMPTS) and marks account verified on match.
bool confirm_email_verification_code(AccountData* account, const std::string& verification_code, const std::string& verified_by, long verified_at, std::string* error_message = nullptr);

// Marks account verified by verified_by at verified_at and clears pending verification state.
// No-op if account is null.
void verify_email(AccountData* account, const std::string& verified_by, long verified_at);

// Marks account unverified and clears verification metadata and pending code state. No-op if null.
void unverify_email(AccountData* account);

// Marks account blocked with actor, reason, and timestamp. No-op if account is null.
void block_account(AccountData* account, const std::string& blocked_by, const std::string& block_reason, long blocked_at);

// Clears blocked status and block metadata on account. No-op if account is null.
void unblock_account(AccountData* account);

// Validates and hashes new_password onto account and updates password_reset_by/at. Returns false
// if account is null or password validation/hashing fails.
bool reset_account_password(AccountData* account, const std::string& new_password, const std::string& reset_by, long reset_at, std::string* error_message = nullptr);

// Creates and writes a new account after checking name/email validity, quarantine/contest guards,
// and existing records. Populates *account when non-null.
bool create_account(const std::string& root_directory, const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// Derives a unique account name from email (up to 1000 candidates) and creates the account via
// create_account. Populates *account when non-null.
bool create_account_for_email(const std::string& root_directory, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// Returns false with "Account authentication failed." (same as a wrong password) when account is
// blocked.
bool check_account_not_blocked(const AccountData& account, std::string* error_message = nullptr);
// Returns false with "Account email verification is still pending." (interpre.cpp compares this
// text) when unverified.
bool check_account_email_verified(const AccountData& account, std::string* error_message = nullptr);

// Authenticates account_name with password: checks blocked status, verifies password, and checks
// email verification. Populates *account (when non-null) on success and also when only email
// verification is still pending.
bool authenticate_account(const std::string& root_directory, const std::string& account_name, const std::string& password, AccountData* account, std::string* error_message = nullptr);

// Validates email, resolves the account record, and delegates to authenticate_account.
bool authenticate_account_by_email(const std::string& root_directory, const std::string& email, const std::string& password, AccountData* account, std::string* error_message = nullptr);

// Records a rejected account-login attempt on the stored account. Unknown or malformed addresses
// return true without writing so failed attempts never reveal whether an account exists.
bool record_account_login_failure(const std::string& root_directory, const std::string& email, const std::string& host, long attempted_at, std::string* error_message = nullptr);

// Clears the failed-login tally after a successful login. Writes nothing if already zero.
bool clear_account_login_failures(const std::string& root_directory, const std::string& account_name, std::string* error_message = nullptr);

// Starts a forgot-password reset for email and sends the reset code.
// - Malformed/unknown addresses and requests within the resend cooldown return true without
//   writing or emailing, preventing an account-existence oracle.
// - Always sets *code_expires_at (when non-null) to synthetic sent_at +
//   PASSWORD_RESET_WINDOW_SECONDS (never stored expiry) so deadlines cannot leak account state.
// - Returns false only on code-generation, persistence, or mail-delivery failure; callers must
//   only log failures and never alter player-visible output or state based on the return value.
bool start_password_reset(const std::string& root_directory, const std::string& email, long sent_at, long* code_expires_at, std::string* error_message = nullptr);

// Validates reset_code without consuming it so callers can reject bad codes early. Wrong codes
// charge an attempt (clearing the code at the cap); valid codes leave the record unchanged.
bool verify_password_reset_code(const std::string& root_directory, const std::string& email, const std::string& reset_code, long attempted_at, std::string* error_message = nullptr);

// Completes a forgot-password reset: validates reset_code and new_password, replaces the password,
// clears reset state and failed-login counters, and marks email verified. Populates *account when
// non-null. Wrong codes charge an attempt (clearing the code at MAX_PASSWORD_RESET_ATTEMPTS);
// reset_code is verified before new_password so password rejection cannot act as a code oracle.
bool complete_password_reset(const std::string& root_directory, const std::string& email, const std::string& reset_code, const std::string& new_password, long reset_at, AccountData* account, std::string* error_message = nullptr);

// Generates and emails a verification code for account_name (enforcing resend cooldown). Succeeds
// without emailing if already verified; populates *account when non-null.
bool start_email_verification(const std::string& root_directory, const std::string& account_name, long sent_at, AccountData* account, std::string* error_message = nullptr);

// Confirms verification_code for account_name and persists either verification success or updated
// failed-attempt state. Populates *account on success when non-null.
bool complete_email_verification(const std::string& root_directory, const std::string& account_name, const std::string& verification_code, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message = nullptr);

// Resolves character_name's owning account into *owner_account_name, using account_cache when
// enabled. Sets *owner_account_name empty and returns true if unlinked; returns false on error.
bool find_linked_character_owner_account(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message = nullptr);

// Uncached owner resolution (bypasses account_cache; uses account_index when authoritative, else
// scans disk). Same return contract as find_linked_character_owner_account.
bool find_linked_character_owner_account_uncached(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message = nullptr);

// Links character_name to account_name after verifying no other account owns it, and writes
// account.json. Populates *account when non-null.
bool admin_link_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Links character_name to account_name (if not already linked) and migrates its legacy files to
// account-native storage. Populates *account and *migration when non-null.
bool admin_link_and_migrate_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Administratively marks account_name's email verified and writes account.json.
bool admin_verify_email(const std::string& root_directory, const std::string& account_name, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message = nullptr);

// Administratively marks account_name's email unverified, sets updated_at, and writes account.json.
bool admin_unverify_email(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Administratively blocks account_name with actor, reason, and timestamp, and writes account.json.
bool admin_block_account(const std::string& root_directory, const std::string& account_name, const std::string& blocked_by, const std::string& block_reason, long blocked_at, AccountData* account, std::string* error_message = nullptr);

// Administratively unblocks account_name, sets updated_at, and writes account.json.
bool admin_unblock_account(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Administratively replaces account_name's password and writes account.json.
bool admin_reset_password(const std::string& root_directory, const std::string& account_name, const std::string& new_password, const std::string& reset_by, long reset_at, AccountData* account, std::string* error_message = nullptr);

// Stages deletion of character_name's account-owned files, removes it from account_name, commits
// account.json, and unlinks staged files (restoring them if account.json is not committed).
bool admin_delete_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Renames a character owned by account_name: moves its account-owned character, object, and
// exploit files and updates account.json. Rolls back moved files if account.json is not committed;
// logs post-commit cleanup failures without reverting.
bool admin_rename_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& new_character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

} // namespace account

#endif
