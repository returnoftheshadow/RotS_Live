#ifndef ACCOUNT_MANAGEMENT_IDENTITY_H
#define ACCOUNT_MANAGEMENT_IDENTITY_H

#include "account_management_types.h"

namespace account {

// Trims surrounding ASCII whitespace and lowercases account_name.
std::string normalize_account_name(const std::string& account_name);

// Trims surrounding ASCII whitespace and lowercases email.
std::string normalize_email(const std::string& email);

// Returns true if account_name is valid; writes any failure reason to *error_message when non-null.
bool is_valid_account_name(const std::string& account_name, std::string* error_message = nullptr);

// Returns true if character_name is valid (allowing short legacy names); writes any failure
// reason to *error_message when non-null.
bool is_valid_character_name(const std::string& character_name, std::string* error_message = nullptr);

// Returns true if email is valid; writes any failure reason to *error_message when non-null.
bool is_valid_email(const std::string& email, std::string* error_message = nullptr);

// Returns true if password meets policy; writes any failure reason to *error_message when non-null.
bool is_valid_password(const std::string& password, std::string* error_message = nullptr);

// Validates password and writes its hash and salt into *password_hash and *password_salt.
// Returns false if either output pointer is null, password is invalid, or generation fails.
bool generate_password_credentials(const std::string& password, std::string* password_hash, std::string* password_salt, std::string* error_message = nullptr);

// Returns true if password matches password_hash.
bool verify_password(const std::string& password, const std::string& password_hash);

// Initializes *account for a new account at created_at. Returns false if account is null,
// inputs are invalid, or password hashing fails.
bool initialize_new_account(const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// Links character_name to account. Returns false if account is null, character_name is empty,
// or the character is already linked.
bool add_character_to_account(AccountData* account, const std::string& character_name, std::string* error_message = nullptr);

// Returns true if account owns character_name (case-insensitive).
bool account_has_character(const AccountData& account, const std::string& character_name);

// Resolves character_name as a 1-based roster row number (under sort and filter) or as a
// character name into *normalized_character_name.
bool select_linked_character(const std::string& root_directory, const AccountData& account,
    const std::string& character_name, RosterSort sort, RosterFilter filter,
    std::string* normalized_character_name, std::string* error_message = nullptr);

// Generates a fresh email verification code for account at sent_at and writes the plaintext code
// to *verification_code. Returns false on null pointers or generation failure.
bool prepare_email_verification_code(AccountData* account, long sent_at, std::string* verification_code, std::string* error_message = nullptr);

// Verifies verification_code against account's pending code, marking account verified on match
// or recording a failed attempt on mismatch.
bool confirm_email_verification_code(AccountData* account, const std::string& verification_code, const std::string& verified_by, long verified_at, std::string* error_message = nullptr);

// Marks account's email verified by verified_by at verified_at. No-op if account is null.
void verify_email(AccountData* account, const std::string& verified_by, long verified_at);

// Marks account's email unverified and clears verification state. No-op if account is null.
void unverify_email(AccountData* account);

// Marks account blocked with actor, reason, and timestamp. No-op if account is null.
void block_account(AccountData* account, const std::string& blocked_by, const std::string& block_reason, long blocked_at);

// Clears blocked status and block metadata on account. No-op if account is null.
void unblock_account(AccountData* account);

// Replaces account's password with new_password and records the reset metadata. Returns false
// if account is null or password validation/hashing fails.
bool reset_account_password(AccountData* account, const std::string& new_password, const std::string& reset_by, long reset_at, std::string* error_message = nullptr);

// Creates and persists a new account. Populates *account when non-null; returns false on
// validation, policy, conflict, or storage failure.
bool create_account(const std::string& root_directory, const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// Creates and persists a new account with a unique name derived from email. Populates *account
// when non-null.
bool create_account_for_email(const std::string& root_directory, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message = nullptr);

// The password login's two checks that need no password, which the harness entry runs too. Each
// returns false with the password login's refusal in error_message: "Account authentication
// failed." when account is blocked, and "Account email verification is still pending." when its
// email address is not verified yet.
bool check_account_not_blocked(const AccountData& account, std::string* error_message = nullptr);
bool check_account_email_verified(const AccountData& account, std::string* error_message = nullptr);

// Authenticates account_name with password. Populates *account (when non-null) on success and
// also when authentication fails only because email verification is still pending.
bool authenticate_account(const std::string& root_directory, const std::string& account_name, const std::string& password, AccountData* account, std::string* error_message = nullptr);

// Authenticates the account registered to email with password. Populates *account (when non-null)
// on success and also when only email verification is still pending.
bool authenticate_account_by_email(const std::string& root_directory, const std::string& email, const std::string& password, AccountData* account, std::string* error_message = nullptr);

// Note a rejected account-login password on the stored account so the owner can be told about it
// the next time they get in. Unknown or malformed addresses are a silent no-op (returning true and
// writing nothing), so a failed attempt never reveals whether an address has an account behind it.
bool record_account_login_failure(const std::string& root_directory, const std::string& email, const std::string& host, long attempted_at, std::string* error_message = nullptr);

// Clear the failure tally after a successful login. Writes nothing when there is nothing to clear.
bool clear_account_login_failures(const std::string& root_directory, const std::string& account_name, std::string* error_message = nullptr);

// Begin a forgot-password reset for the account at this address. Malformed addresses, addresses
// with no account, and repeat requests inside the resend cooldown all return true having written
// and mailed nothing -- a failed request must never reveal whether an account exists.
// *code_expires_at is always sent_at + CODE_LIFETIME_SECONDS: a synthetic value derived
// only from the caller's clock, never from stored state. The caller stamps a visible connection
// deadline from it, so anything account-dependent here would leak through how long the connection
// lived. Inside the cooldown the pending code may therefore expire slightly before the deadline.
// The return value says whether the mail was actually sent; it distinguishes a send failure from
// success and nothing else, and must never change anything the player can observe.
bool start_password_reset(const std::string& root_directory, const std::string& email, long sent_at, long* code_expires_at, std::string* error_message = nullptr);

// Check a reset code WITHOUT consuming it, so the player learns a code is wrong at the code prompt
// rather than after typing a new password twice. A wrong code costs an attempt exactly as the
// completing call would; a correct one changes nothing at all.
bool verify_password_reset_code(const std::string& root_directory, const std::string& email, const std::string& reset_code, long attempted_at, std::string* error_message = nullptr);

// Finish a forgot-password reset. Fails for an unknown address, a missing or expired code, a wrong
// code, or a password the policy rejects. The fifth wrong code clears the stored code so a
// reconnect cannot resume against it. On success the reset state is cleared, the address is marked
// verified (mailbox control was just proven) and the failed-login tally is reset. Populates
// *account when non-null.
bool complete_password_reset(const std::string& root_directory, const std::string& email, const std::string& reset_code, const std::string& new_password, long reset_at, AccountData* account, std::string* error_message = nullptr);

// Generates and emails a verification code for account_name (enforcing resend cooldown). Succeeds
// without emailing if already verified; populates *account when non-null.
bool start_email_verification(const std::string& root_directory, const std::string& account_name, long sent_at, AccountData* account, std::string* error_message = nullptr);

// Confirms verification_code for account_name and persists either verification success or updated
// failed-attempt state. Populates *account on success when non-null.
bool complete_email_verification(const std::string& root_directory, const std::string& account_name, const std::string& verification_code, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message = nullptr);

// Resolves character_name's owning account into *owner_account_name. Sets *owner_account_name
// empty and returns true if unlinked; returns false on error.
bool find_linked_character_owner_account(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message = nullptr);

// Bypasses the owner cache. An authoritative index can resolve the owner without
// verifying that the account file still exists or parses.
bool find_linked_character_owner_account_uncached(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message = nullptr);

// Links character_name to account_name and persists the change, failing if another account owns
// it. Populates *account when non-null.
bool admin_link_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Links character_name to account_name (if not already linked) and migrates its legacy files to
// account-native storage. Populates *account and *migration when non-null.
bool admin_link_and_migrate_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, CharacterMigrationData* migration, std::string* error_message = nullptr);

// Administratively marks account_name's email verified and persists the account. Populates
// *account when non-null.
bool admin_verify_email(const std::string& root_directory, const std::string& account_name, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message = nullptr);

// Administratively marks account_name's email unverified and persists the account. Populates
// *account when non-null.
bool admin_unverify_email(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Administratively blocks account_name and persists the account. Populates *account when non-null.
bool admin_block_account(const std::string& root_directory, const std::string& account_name, const std::string& blocked_by, const std::string& block_reason, long blocked_at, AccountData* account, std::string* error_message = nullptr);

// Administratively unblocks account_name and persists the account. Populates *account when
// non-null.
bool admin_unblock_account(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Administratively replaces account_name's password and persists the account. Populates *account
// when non-null.
bool admin_reset_password(const std::string& root_directory, const std::string& account_name, const std::string& new_password, const std::string& reset_by, long reset_at, AccountData* account, std::string* error_message = nullptr);

// Whether no old player file named after a converted character is left in players/. Such a file
// would become a character of its own once the account stops listing the name, so the character is
// neither renamed nor deleted until staff move it away. False, with the reason in *error_message,
// also when the folder cannot be read.
bool is_free_of_old_player_files(const std::string& root_directory, const std::string& character_name, std::string* error_message);

// Whether character_name, a converted character, may get new_character_name: no old player file of
// its own name is left (is_free_of_old_player_files), and no account has the new name. False sets
// *error_message. Checks nothing that depends on the character's own account.
bool may_take_new_name(const std::string& root_directory, const std::string& character_name, const std::string& new_character_name, std::string* error_message);

// Stages the character, object, and exploit files for deletion and removes the character
// from the roster. On success, writes the updated account to *account when non-null.
// Before the account update commits, failure triggers an attempt to restore staged files.
// After commit, cleanup failures are logged and deletion still succeeds.
// Refuses a converted character that is not free of old player files.
bool admin_delete_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

// Renames a character the account owns: moves its three account-owned files and rewrites both the
// `characters` list and the matching `character_links` row. All of it, or none of it -- a failure
// anywhere restores every file it had already moved and leaves account.json untouched. Refuses
// whatever may_take_new_name refuses.
//
// This exists because rename_char (db.cpp) was written for legacy storage, where deleting the
// character's file was harmless: the character was simply re-saved under its new name. For an
// account-native character the same delete destroys the only copy, and the account goes on listing
// a name whose file is gone.
bool admin_rename_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& new_character_name, long updated_at, AccountData* account, std::string* error_message = nullptr);

} // namespace account

#endif
