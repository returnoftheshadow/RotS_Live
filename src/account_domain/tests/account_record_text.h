#ifndef ROTS_ACCOUNT_DOMAIN_TESTS_ACCOUNT_RECORD_TEXT_H
#define ROTS_ACCOUNT_DOMAIN_TESTS_ACCOUNT_RECORD_TEXT_H

#include "rots/persistence_dto/account_record.h"

#include <sstream>
#include <string>

namespace rots::account_domain::testing_support {

// Returns one line for each field an account operation may change, so that two records can be
// compared whole and a difference names its field.
inline std::string record_text(const persistence_dto::AccountRecord& record)
{
    std::ostringstream text;
    text << "account_name=" << record.account_name << "\n"
         << "normalized_email=" << record.normalized_email << "\n"
         << "password_hash=" << record.password_hash << "\n"
         << "password_salt=" << record.password_salt << "\n";
    for (const std::string& character : record.characters) {
        text << "character=" << character << "\n";
    }
    text << "last_played_character=" << record.last_played_character << "\n"
         << "email_verified=" << record.email_verified << "\n"
         << "email_verified_by=" << record.email_verified_by << "\n"
         << "email_verified_at=" << record.email_verified_at << "\n"
         << "verification_code_hash=" << record.verification_code_hash << "\n"
         << "verification_code_sent_at=" << record.verification_code_sent_at << "\n"
         << "verification_code_expires_at=" << record.verification_code_expires_at << "\n"
         << "verification_attempt_count=" << record.verification_attempt_count << "\n"
         << "verification_last_attempt_at=" << record.verification_last_attempt_at << "\n"
         << "blocked=" << record.blocked << "\n"
         << "blocked_by=" << record.blocked_by << "\n"
         << "block_reason=" << record.block_reason << "\n"
         << "blocked_at=" << record.blocked_at << "\n"
         << "created_at=" << record.created_at << "\n"
         << "updated_at=" << record.updated_at << "\n"
         << "password_reset_at=" << record.password_reset_at << "\n"
         << "password_reset_by=" << record.password_reset_by << "\n"
         << "failed_login_count=" << record.failed_login_count << "\n"
         << "failed_login_last_at=" << record.failed_login_last_at << "\n"
         << "failed_login_last_host=" << record.failed_login_last_host << "\n"
         << "password_reset_code_hash=" << record.password_reset_code_hash << "\n"
         << "password_reset_code_sent_at=" << record.password_reset_code_sent_at << "\n"
         << "password_reset_code_expires_at=" << record.password_reset_code_expires_at << "\n"
         << "password_reset_attempt_count=" << record.password_reset_attempt_count << "\n";
    return text.str();
}

// Returns an unverified, unblocked record. Every other field record_text prints differs from a new
// record's, so that a change to a field an operation should leave alone shows.
inline persistence_dto::AccountRecord make_full_record()
{
    persistence_dto::AccountRecord record;
    record.account_name = "player";
    record.normalized_email = "player@example.com";
    record.password_hash = "hash:OldPass1";
    record.password_salt = "old salt";
    record.characters = { "aragorn", "legolas" };
    record.last_played_character = "legolas";
    record.email_verified_by = "earlier";
    record.email_verified_at = 11;
    record.verification_code_hash = "hash:111111";
    record.verification_code_sent_at = 1000;
    record.verification_code_expires_at = 1900;
    record.verification_attempt_count = 2;
    record.verification_last_attempt_at = 1010;
    record.blocked_by = "nobody";
    record.block_reason = "nothing";
    record.blocked_at = 12;
    record.created_at = 13;
    record.updated_at = 1011;
    record.password_reset_at = 14;
    record.password_reset_by = "someone";
    record.failed_login_count = 3;
    record.failed_login_last_at = 15;
    record.failed_login_last_host = "old.example.com";
    record.password_reset_code_hash = "hash:222222";
    record.password_reset_code_sent_at = 1000;
    record.password_reset_code_expires_at = 1900;
    record.password_reset_attempt_count = 1;
    return record;
}

} // namespace rots::account_domain::testing_support

#endif
