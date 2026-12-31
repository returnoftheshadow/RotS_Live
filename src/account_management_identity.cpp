#include "account_management_identity.h"

#include "account_cache.h"
#include "account_index.h"
#include "account_interrupted_changes.h"
#include "account_management.h"
#include "account_management_error_message.h"
#include "account_management_filesystem.h"
#include "account_management_legacy_conversion.h"
#include "account_management_record_lookup.h"
#include "account_management_stored_paths.h"
#include "rots/account_domain/account_changes.h"
#include "rots/account_domain/account_emails.h"
#include "rots/account_domain/code_answers.h"
#include "rots/account_domain/email_redaction.h"
#include "rots/account_domain/identity_rules.h"
#include "rots/account_domain/mailed_code.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"

#include <cerrno>
#include <crypt.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>

namespace account {

namespace {
    namespace domain = rots::account_domain;

    // Writes why the text was refused, or "" when it was not. Returns whether it was accepted.
    bool report_rule(
        const std::optional<domain::IdentityError>& refusal, std::string* out_error_message)
    {
        if (!refusal) {
            set_error(out_error_message, "");
            return true;
        }

        const std::string reason(domain::describe(*refusal));
        set_error(out_error_message, reason);
        return false;
    }

    std::string read_secure_random_bytes(size_t byte_count)
    {
        std::string bytes(byte_count, '\0');
        FILE* file = std::fopen("/dev/urandom", "r");
        if (file == nullptr)
            return "";

        const size_t bytes_read = std::fread(bytes.data(), sizeof(char), byte_count, file);
        std::fclose(file);
        if (bytes_read != byte_count)
            return "";

        return bytes;
    }

    std::string encode_salt(const std::string& random_bytes)
    {
        static constexpr char kSaltAlphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./";

        std::string salt;
        salt.reserve(random_bytes.size());
        for (unsigned char value : random_bytes)
            salt += kSaltAlphabet[value % (sizeof(kSaltAlphabet) - 1)];

        return salt;
    }

    // Generates a 16-byte random salt and SHA-512 crypt hash into *secret_hash and *secret_salt.
    bool generate_hash_for_secret(const std::string& secret, std::string* secret_hash, std::string* secret_salt, std::string* error_message)
    {
        if (secret_hash == nullptr || secret_salt == nullptr) {
            set_error(error_message, "Secret hash and salt outputs must not be null.");
            return false;
        }

        const std::string random_bytes = read_secure_random_bytes(16);
        if (random_bytes.empty()) {
            set_error(error_message, "Failed to read secure random bytes for credential generation.");
            return false;
        }

        *secret_salt = encode_salt(random_bytes);
        const std::string salt_spec = "$6$" + *secret_salt + "$";
        char* hashed_secret = crypt(secret.c_str(), salt_spec.c_str());
        if (hashed_secret == nullptr) {
            set_error(error_message, "Failed to hash credential.");
            return false;
        }

        *secret_hash = hashed_secret;
        set_error(error_message, "");
        return true;
    }

    std::string generate_numeric_verification_code()
    {
        const std::string random_bytes = read_secure_random_bytes(4);
        if (random_bytes.size() != 4)
            return "";

        unsigned int value = 0;
        for (unsigned char byte : random_bytes)
            value = (value << 8) | byte;

        char code[7];
        std::snprintf(code, sizeof(code), "%06u", value % 1000000);
        return code;
    }

    std::string configured_sendmail_command()
    {
        const char* configured_command = std::getenv("ROTS_SENDMAIL_COMMAND");
        if (configured_command == nullptr)
            return "/usr/sbin/sendmail -t -oi";

        const std::string trimmed_command(ascii::trim(configured_command));
        if (trimmed_command.empty())
            return "/usr/sbin/sendmail -t -oi";

        return trimmed_command;
    }

    // Splits a shell-style command string (handling quotes and backslash escapes) into *arguments.
    bool split_command_arguments(const std::string& command, std::vector<std::string>* arguments, std::string* error_message)
    {
        if (arguments == nullptr) {
            set_error(error_message, "Sendmail command arguments output must not be null.");
            return false;
        }

        arguments->clear();
        std::string current_argument;
        bool in_single_quotes = false;
        bool in_double_quotes = false;
        bool escaping = false;

        for (char character : command) {
            if (escaping) {
                current_argument += character;
                escaping = false;
                continue;
            }

            if (character == '\\') {
                escaping = true;
                continue;
            }

            if (in_single_quotes) {
                if (character == '\'')
                    in_single_quotes = false;
                else
                    current_argument += character;
                continue;
            }

            if (in_double_quotes) {
                if (character == '"')
                    in_double_quotes = false;
                else
                    current_argument += character;
                continue;
            }

            if (character == '\'') {
                in_single_quotes = true;
                continue;
            }

            if (character == '"') {
                in_double_quotes = true;
                continue;
            }

            if (std::isspace(static_cast<unsigned char>(character))) {
                if (!current_argument.empty()) {
                    arguments->push_back(current_argument);
                    current_argument.clear();
                }
                continue;
            }

            current_argument += character;
        }

        if (escaping || in_single_quotes || in_double_quotes) {
            set_error(error_message, "The configured sendmail command contains unmatched quoting or escaping.");
            return false;
        }

        if (!current_argument.empty())
            arguments->push_back(current_argument);

        if (arguments->empty()) {
            set_error(error_message, "The configured sendmail command must not be empty.");
            return false;
        }

        set_error(error_message, "");
        return true;
    }

    // Forks configured_sendmail_command() and pipes an RFC-822 email message to its stdin.
    bool send_email_message(const std::string& recipient, const std::string& subject, const std::string& body, std::string* error_message)
    {
        const std::string sendmail_command = configured_sendmail_command();
        std::vector<std::string> sendmail_arguments;
        if (!split_command_arguments(sendmail_command, &sendmail_arguments, error_message))
            return false;

        // Built before the fork: the background log's thread may hold a lock on memory just then, so
        // the child must not allocate any.
        std::vector<char*> sendmail_argv;
        sendmail_argv.reserve(sendmail_arguments.size() + 1);
        for (std::string& argument : sendmail_arguments)
            sendmail_argv.push_back(argument.data());
        sendmail_argv.push_back(nullptr);

        int pipe_fds[2];
        if (pipe(pipe_fds) != 0) {
            set_error(error_message, "Failed to create an email-delivery pipe.");
            return false;
        }

        pid_t child_pid = fork();
        if (child_pid < 0) {
            close(pipe_fds[0]);
            close(pipe_fds[1]);
            set_error(error_message, "Failed to fork the email-delivery process.");
            return false;
        }

        if (child_pid == 0) {
            if (dup2(pipe_fds[0], STDIN_FILENO) < 0)
                _exit(127);

            close(pipe_fds[0]);
            close(pipe_fds[1]);
            execvp(sendmail_argv[0], sendmail_argv.data());
            _exit(127);
        }

        close(pipe_fds[0]);
        std::ostringstream message;
        message << "To: " << recipient << "\n";
        message << "From: RotS Account Verification <noreply@rotsmud.org>\n";
        message << "Subject: " << subject << "\n\n";
        message << body << "\n";

        const std::string message_text = message.str();
        size_t write_offset = 0;
        while (write_offset < message_text.size()) {
            const ssize_t bytes_written = write(pipe_fds[1], message_text.data() + write_offset, message_text.size() - write_offset);
            if (bytes_written < 0) {
                if (errno == EINTR)
                    continue;

                close(pipe_fds[1]);
                int status = 0;
                while (waitpid(child_pid, &status, 0) < 0 && errno == EINTR) { }
                set_error(error_message, "Failed to write the verification email to the delivery process: " + std::string(std::strerror(errno)));
                return false;
            }

            write_offset += static_cast<size_t>(bytes_written);
        }

        if (close(pipe_fds[1]) != 0) {
            int status = 0;
            while (waitpid(child_pid, &status, 0) < 0 && errno == EINTR) { }
            set_error(error_message, "Failed to close the verification email stream cleanly: " + std::string(std::strerror(errno)));
            return false;
        }

        int child_status = 0;
        while (waitpid(child_pid, &child_status, 0) < 0) {
            if (errno == EINTR)
                continue;

            set_error(error_message, "Failed to wait for the email-delivery process: " + std::string(std::strerror(errno)));
            return false;
        }

        if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0) {
            if (WIFEXITED(child_status)) {
                set_error(error_message, "sendmail reported a delivery failure with exit code " + std::to_string(WEXITSTATUS(child_status)) + ".");
            } else if (WIFSIGNALED(child_status)) {
                set_error(error_message, "sendmail reported a delivery failure after signal " + std::to_string(WTERMSIG(child_status)) + ".");
            } else {
                set_error(error_message, "sendmail reported a delivery failure with unexpected process status.");
            }
            return false;
        }

        set_error(error_message, "");
        return true;
    }

    bool send_verification_email(const AccountData& account, const std::string& verification_code, std::string* error_message)
    {
        const domain::AccountEmail email
            = domain::verification_email(account.normalized_email, verification_code);
        return send_email_message(
            account.normalized_email, email.subject, email.body, error_message);
    }

    bool send_password_reset_email(const AccountData& account, const std::string& reset_code, std::string* error_message)
    {
        const domain::AccountEmail email
            = domain::password_reset_email(account.normalized_email, reset_code);
        return send_email_message(
            account.normalized_email, email.subject, email.body, error_message);
    }
} // namespace

std::string format_character_name_for_display(const std::string& character_name)
{
    if (character_name.empty())
        return character_name;

    std::string formatted_name = character_name;
    formatted_name[0] = ascii::to_upper(formatted_name[0]);
    return formatted_name;
}

std::string normalize_account_name(const std::string& account_name)
{
    return domain::normalize_identity(account_name);
}

std::string normalize_email(const std::string& email)
{
    return domain::normalize_identity(email);
}

bool is_valid_account_name(const std::string& account_name, std::string* error_message)
{
    const std::optional<domain::IdentityError> refusal = domain::check_account_name(account_name);
    return report_rule(refusal, error_message);
}

// Validates path components for existing/legacy characters; new-character minimum length is
// enforced separately by valid_name() in ban.cpp.
bool is_valid_character_name(const std::string& character_name, std::string* error_message)
{
    const std::optional<domain::IdentityError> refusal
        = domain::check_character_name(character_name);
    return report_rule(refusal, error_message);
}

bool is_valid_email(const std::string& email, std::string* error_message)
{
    const std::optional<domain::IdentityError> refusal = domain::check_email(email);
    return report_rule(refusal, error_message);
}

bool is_valid_password(const std::string& password, std::string* error_message)
{
    const std::optional<domain::IdentityError> refusal = domain::check_password(password);
    return report_rule(refusal, error_message);
}

bool generate_password_credentials(const std::string& password, std::string* password_hash, std::string* password_salt, std::string* error_message)
{
    if (password_hash == nullptr || password_salt == nullptr) {
        set_error(error_message, "Password hash and salt outputs must not be null.");
        return false;
    }

    std::string validation_error;
    if (!is_valid_password(password, &validation_error)) {
        set_error(error_message, validation_error);
        return false;
    }

    return generate_hash_for_secret(password, password_hash, password_salt, error_message);
}

bool verify_password(const std::string& password, const std::string& password_hash)
{
    if (password_hash.empty())
        return false;

    char* hashed_password = crypt(password.c_str(), password_hash.c_str());
    if (hashed_password == nullptr)
        return false;

    return password_hash == hashed_password;
}

namespace {

// Whether code is the one code_hash was made from. Passed to the domain's answer functions.
bool code_matches(std::string_view code, const std::string& code_hash)
{
    const std::string code_text(code);
    return verify_password(code_text, code_hash);
}

} // namespace

bool initialize_new_account(const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    std::string validation_error;
    if (!is_valid_account_name(account_name, &validation_error)) {
        set_error(error_message, validation_error);
        return false;
    }

    std::string password_hash;
    std::string password_salt;
    if (!generate_password_credentials(password, &password_hash, &password_salt, error_message)) {
        return false;
    }

    const std::string normalized_name = normalize_account_name(account_name);
    const std::string normalized_email = normalize_email(email);
    AccountData new_account;
    domain::fill_new_account(
        new_account, normalized_name, normalized_email, password_hash, password_salt, created_at);
    *account = std::move(new_account);
    set_error(error_message, "");
    return true;
}

bool prepare_email_verification_code(AccountData* account, long sent_at, std::string* verification_code, std::string* error_message)
{
    if (account == nullptr || verification_code == nullptr) {
        set_error(error_message, "Account and verification-code outputs must not be null.");
        return false;
    }

    const std::string generated_code = generate_numeric_verification_code();
    if (generated_code.empty()) {
        set_error(error_message, "Failed to generate an email verification code.");
        return false;
    }

    std::string verification_hash;
    std::string verification_salt;
    if (!generate_hash_for_secret(
            generated_code, &verification_hash, &verification_salt, error_message)) {
        return false;
    }

    domain::store_verification_code(*account, verification_hash, sent_at);
    *verification_code = generated_code;

    set_error(error_message, "");
    return true;
}

bool confirm_email_verification_code(AccountData* account, const std::string& verification_code, const std::string& verified_by, long verified_at, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    const domain::CodeAnswer answer = domain::answer_verification_code(
        *account, verification_code, verified_by, verified_at, code_matches);
    switch (answer) {
    case domain::CodeAnswer::ACCEPTED:
    case domain::CodeAnswer::ALREADY_VERIFIED:
        set_error(error_message, "");
        return true;
    case domain::CodeAnswer::BLANK:
        set_error(error_message, "Verification code must not be empty.");
        break;
    case domain::CodeAnswer::NOT_PENDING:
        set_error(error_message, "No email verification code is currently pending.");
        break;
    case domain::CodeAnswer::EXPIRED:
        set_error(error_message, "That verification code has expired.");
        break;
    case domain::CodeAnswer::WRONG:
        set_error(error_message, "That verification code is invalid.");
        break;
    case domain::CodeAnswer::EXHAUSTED:
        set_error(error_message,
            "Too many invalid verification attempts. Please request a new verification code.");
        break;
    }
    return false;
}

void verify_email(AccountData* account, const std::string& verified_by, long verified_at)
{
    if (account == nullptr)
        return;

    domain::mark_email_verified(*account, verified_by, verified_at);
}

void unverify_email(AccountData* account)
{
    if (account == nullptr)
        return;

    domain::mark_email_unverified(*account);
}

bool account_has_character(const AccountData& account, const std::string& character_name)
{
    const std::string normalized_character_name = normalize_account_name(character_name);
    return std::find_if(account.characters.begin(), account.characters.end(),
               [&normalized_character_name](const std::string& linked_character_name) {
                   return normalize_account_name(linked_character_name) == normalized_character_name;
               })
        != account.characters.end();
}

bool select_linked_character(const std::string& root_directory, const AccountData& account,
    const std::string& character_name, RosterSort sort, RosterFilter filter,
    std::string* normalized_character_name, std::string* error_message)
{
    if (normalized_character_name == nullptr) {
        set_error(error_message, "Character output parameter must not be null.");
        return false;
    }

    const std::string trimmed_selection(ascii::trim(character_name));
    if (trimmed_selection.empty()) {
        set_error(error_message, "Character selection must not be empty.");
        return false;
    }

    bool selection_is_numeric = true;
    for (char character : trimmed_selection) {
        if (!std::isdigit(static_cast<unsigned char>(character))) {
            selection_is_numeric = false;
            break;
        }
    }

    if (selection_is_numeric) {
        // Use ordered_roster_indices so numeric selection matches the displayed row numbers.
        const std::vector<size_t> indices = ordered_roster_indices(root_directory, account, sort, filter);

        char* end_ptr = nullptr;
        const unsigned long selected_row = std::strtoul(trimmed_selection.c_str(), &end_ptr, 10);
        if (end_ptr == nullptr || *end_ptr != '\0' || selected_row == 0 || selected_row > indices.size()) {
            set_error(error_message, "Select a linked character by number or name, or enter 0 to return to the account menu.");
            return false;
        }

        *normalized_character_name = normalize_account_name(account.characters[indices[selected_row - 1]]);
        set_error(error_message, "");
        return true;
    }

    // Name selection ignores the active filter so characters remain reachable, while still using
    // ordered_roster_indices to apply the same sort and display cap as the roster.
    const std::string normalized_selection = normalize_account_name(trimmed_selection);
    const std::vector<size_t> unfiltered_indices = ordered_roster_indices(root_directory, account, sort, RosterFilter::None);
    for (size_t index : unfiltered_indices) {
        const std::string normalized_linked_name = normalize_account_name(account.characters[index]);
        if (normalized_linked_name != normalized_selection)
            continue;

        *normalized_character_name = normalized_linked_name;
        set_error(error_message, "");
        return true;
    }

    set_error(error_message, "Select a linked character by number or name, or enter 0 to return to the account menu.");
    return false;
}

bool add_character_to_account(AccountData* account, const std::string& character_name, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    const std::string normalized_character_name = normalize_account_name(character_name);
    if (normalized_character_name.empty()) {
        set_error(error_message, "Character names must not be empty.");
        return false;
    }

    if (account_has_character(*account, normalized_character_name)) {
        set_error(error_message, "Character is already linked to this account.");
        return false;
    }

    account->characters.push_back(normalized_character_name);
    sync_character_links_from_characters(account);
    set_error(error_message, "");
    return true;
}

void block_account(AccountData* account, const std::string& blocked_by, const std::string& block_reason, long blocked_at)
{
    if (account == nullptr)
        return;

    domain::mark_blocked(*account, blocked_by, block_reason, blocked_at);
}

void unblock_account(AccountData* account)
{
    if (account == nullptr)
        return;

    domain::mark_unblocked(*account);
}

bool reset_account_password(AccountData* account, const std::string& new_password, const std::string& reset_by, long reset_at, std::string* error_message)
{
    if (account == nullptr) {
        set_error(error_message, "Account output parameter must not be null.");
        return false;
    }

    std::string password_hash;
    std::string password_salt;
    if (!generate_password_credentials(new_password, &password_hash, &password_salt, error_message))
        return false;

    domain::replace_password(*account, password_hash, password_salt, reset_by, reset_at);
    set_error(error_message, "");
    return true;
}

bool create_account(const std::string& root_directory, const std::string& account_name, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;
    if (!is_valid_email(email, error_message))
        return false;

    // Reject emails the authoritative index already holds or marks contested: a record that went
    // unreadable after boot or two conflicting records would otherwise look free to lookup below.
    if (account_index_is_authoritative_for(root_directory)) {
        std::string occupied_path;
        if (account_index::find_path_by_email(email, &occupied_path, nullptr)
            || account_index::is_contested_email(email)) {
            set_error(error_message, "An account already exists for that email address.");
            return false;
        }
    }

    // Quarantine checks are not gated on index authority: an unreadable bucket disables index
    // lookups at boot, which is when these reservations prevent overwriting unseen records.
    if (account_index::is_quarantined(email) || email_bucket_is_quarantined(root_directory, email)) {
        set_error(error_message, "That email address cannot be used right now.");
        return false;
    }

    // Fallback full scan for non-authoritative roots (see create_account_for_email).
    if (!account_index_is_authoritative_for(root_directory)) {
        std::string storage_error;
        if (account_storage_contains_unreadable_records(root_directory, &storage_error)) {
            set_error(error_message, storage_error);
            return false;
        }
    }

    AccountData existing_email_account;
    if (find_account_by_email_internal(root_directory, email, &existing_email_account, nullptr)) {
        set_error(error_message, "An account already exists for that email address.");
        return false;
    }

    AccountData existing_account;
    std::string read_error;
    if (read_account_file(root_directory, account_name, &existing_account, &read_error)) {
        set_error(error_message, "Account already exists.");
        return false;
    }

    std::string existing_account_path;
    if (find_account_file_path_by_account_name(root_directory, account_name, &existing_account_path, nullptr)) {
        set_error(error_message, "Existing account file could not be read safely.");
        return false;
    }

    AccountData new_account;
    if (!initialize_new_account(account_name, email, password, created_at, &new_account, error_message))
        return false;

    if (!write_account_file(root_directory, new_account, error_message))
        return false;

    if (account)
        *account = new_account;

    set_error(error_message, "");
    return true;
}

bool create_account_for_email(const std::string& root_directory, const std::string& email, const std::string& password, long created_at, AccountData* account, std::string* error_message)
{
    if (!is_valid_email(email, error_message))
        return false;

    // Same pre-creation email and quarantine guards as create_account, checked before iterating
    // candidate account names.
    if (account_index_is_authoritative_for(root_directory)) {
        std::string occupied_path;
        if (account_index::find_path_by_email(email, &occupied_path, nullptr)
            || account_index::is_contested_email(email)) {
            set_error(error_message, "An account already exists for that email address.");
            return false;
        }
    }

    // Not gated on index authority; see create_account.
    if (account_index::is_quarantined(email) || email_bucket_is_quarantined(root_directory, email)) {
        set_error(error_message, "That email address cannot be used right now.");
        return false;
    }

    // Skip the full-disk unreadable-record scan when the index is authoritative: boot already
    // quarantined unreadable records (checked above) and write_account_file guards the target path.
    // The scan parses every account record and is reachable from the login prompt before
    // authentication, so it must not run on the live path. Non-authoritative roots (e.g., tests or
    // alternate trees) still run the full scan.
    if (!account_index_is_authoritative_for(root_directory)) {
        std::string storage_error;
        if (account_storage_contains_unreadable_records(root_directory, &storage_error)) {
            set_error(error_message, storage_error);
            return false;
        }
    }

    AccountData existing_account;
    if (find_account_by_email_internal(root_directory, email, &existing_account, nullptr)) {
        set_error(error_message, "An account already exists for that email address.");
        return false;
    }

    const std::string normalized_email = normalize_email(email);
    for (int sequence_number = 0; sequence_number < domain::ACCOUNT_NAME_CANDIDATES;
        ++sequence_number) {
        const std::string candidate_name
            = domain::account_name_candidate(normalized_email, sequence_number);
        AccountData candidate_account;
        std::string create_error;
        if (create_account(root_directory, candidate_name, normalized_email, password, created_at, &candidate_account, &create_error)) {
            if (account)
                *account = candidate_account;

            set_error(error_message, "");
            return true;
        }

        if (create_error != "Account already exists.") {
            set_error(error_message, create_error);
            return false;
        }
    }

    set_error(error_message, "Unable to allocate a unique account record for that email address.");
    return false;
}

bool check_account_not_blocked(const AccountData& account, std::string* error_message)
{
    if (account.blocked) {
        set_error(error_message, "Account authentication failed.");
        return false;
    }
    return true;
}

bool check_account_email_verified(const AccountData& account, std::string* error_message)
{
    if (!account.email_verified) {
        set_error(error_message, "Account email verification is still pending.");
        return false;
    }
    return true;
}

bool authenticate_account(const std::string& root_directory, const std::string& account_name, const std::string& password, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, nullptr)) {
        set_error(error_message, "Account authentication failed.");
        return false;
    }

    // Clear any runtime-unreadable mark once the record reads cleanly (plain logins do not write
    // account.json, so the write chokepoint alone would leave a manually repaired record flagged).
    if (account_index_is_authoritative_for(root_directory))
        account_index::clear_unreadable_at_runtime(normalize_email(stored_account.normalized_email));

    // Check blocked status before hashing the password, and populate *account for pending email
    // verification only after the password matches. Keep checks in sync with TokenEntryPolicy.
    if (!check_account_not_blocked(stored_account, error_message)) {
        return false;
    }

    if (!verify_password(password, stored_account.password_hash)) {
        set_error(error_message, "Account authentication failed.");
        return false;
    }

    if (!check_account_email_verified(stored_account, error_message)) {
        if (account) {
            *account = stored_account;
        }
        return false;
    }

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool authenticate_account_by_email(const std::string& root_directory, const std::string& email, const std::string& password, AccountData* account, std::string* error_message)
{
    if (!is_valid_email(email, error_message))
        return false;

    AccountData stored_account;
    if (!find_account_by_email_internal(root_directory, email, &stored_account, nullptr)) {
        set_error(error_message, "Account authentication failed.");
        return false;
    }

    return authenticate_account(root_directory, stored_account.account_name, password, account, error_message);
}

bool record_account_login_failure(const std::string& root_directory, const std::string& email, const std::string& host, long attempted_at, std::string* error_message)
{
    if (!is_valid_email(email, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    AccountData stored_account;
    if (!find_account_by_email_internal(root_directory, email, &stored_account, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    domain::add_login_failure(stored_account, host, attempted_at);

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    set_error(error_message, "");
    return true;
}

bool clear_account_login_failures(const std::string& root_directory, const std::string& account_name, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    if (!domain::has_login_failures(stored_account)) {
        set_error(error_message, "");
        return true;
    }

    domain::forget_login_failures(stored_account);

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    set_error(error_message, "");
    return true;
}

bool start_password_reset(const std::string& root_directory, const std::string& email, long sent_at, long* code_expires_at, std::string* error_message)
{
    // Set unconditionally up front: every early return below must leave the caller with the same
    // observable deadline, or the timeout becomes an account-existence oracle.
    if (code_expires_at != nullptr)
        *code_expires_at = domain::code_expiry(sent_at);

    if (!is_valid_email(email, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    AccountData stored_account;
    if (!find_account_by_email_internal(root_directory, email, &stored_account, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    if (domain::seconds_until_resend(stored_account.password_reset_code_sent_at, sent_at) > 0) {
        // Suppress resends and keep the synthetic expiry even if the attempt limit
        // has already invalidated the previous code.
        set_error(error_message, "");
        return true;
    }

    const std::string generated_code = generate_numeric_verification_code();
    if (generated_code.empty()) {
        set_error(error_message, "Failed to generate a password reset code.");
        return false;
    }

    std::string reset_hash;
    std::string reset_salt;
    if (!generate_hash_for_secret(generated_code, &reset_hash, &reset_salt, error_message)) {
        return false;
    }

    domain::store_reset_code(stored_account, reset_hash, sent_at);

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (!send_password_reset_email(stored_account, generated_code, error_message))
        return false;

    set_error(error_message, "");
    return true;
}

namespace {

// Shared by verify_password_reset_code and complete_password_reset. Validates email and code,
// charges an attempt on mismatch (clearing the code at the cap), and writes only on mismatch.
bool check_password_reset_code(const std::string& root_directory, const std::string& email, const std::string& reset_code, long attempted_at, AccountData* stored_account, std::string* error_message)
{
    if (!is_valid_email(email, nullptr)) {
        set_error(error_message, "That reset code is invalid.");
        return false;
    }

    if (!find_account_by_email_internal(root_directory, email, stored_account, nullptr)) {
        set_error(error_message, "That reset code is invalid.");
        return false;
    }

    const domain::CodeAnswer answer
        = domain::answer_reset_code(*stored_account, reset_code, attempted_at, code_matches);
    if (answer == domain::CodeAnswer::ACCEPTED) {
        set_error(error_message, "");
        return true;
    }

    if (answer == domain::CodeAnswer::EXPIRED) {
        set_error(error_message, "That reset code has expired.");
        return false;
    }

    if (answer == domain::CodeAnswer::WRONG || answer == domain::CodeAnswer::EXHAUSTED) {
        // Best-effort persistence of failed attempts; caller disconnects on this error regardless.
        const bool write_succeeded = write_account_file(root_directory, *stored_account, nullptr);
        (void)write_succeeded;
    }

    std::string refusal = "That reset code is invalid.";
    if (answer == domain::CodeAnswer::EXHAUSTED) {
        refusal = "Too many invalid reset codes.";
    }
    set_error(error_message, refusal);
    return false;
}

} // namespace

bool verify_password_reset_code(const std::string& root_directory, const std::string& email, const std::string& reset_code, long attempted_at, std::string* error_message)
{
    AccountData stored_account;
    return check_password_reset_code(root_directory, email, reset_code, attempted_at, &stored_account, error_message);
}

bool complete_password_reset(const std::string& root_directory, const std::string& email, const std::string& reset_code, const std::string& new_password, long reset_at, AccountData* account, std::string* error_message)
{
    AccountData stored_account;
    if (!check_password_reset_code(root_directory, email, reset_code, reset_at, &stored_account, error_message))
        return false;

    // Validate the password only after the code is known good, so a rejected password never tells
    // an attacker their guessed code was right.
    if (!is_valid_password(new_password, error_message))
        return false;

    std::string password_hash;
    std::string password_salt;
    if (!generate_password_credentials(new_password, &password_hash, &password_salt, error_message)) {
        return false;
    }

    domain::finish_password_reset(stored_account, password_hash, password_salt, reset_at);
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account != nullptr)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool start_email_verification(const std::string& root_directory, const std::string& account_name, long sent_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    if (stored_account.email_verified) {
        if (account)
            *account = stored_account;
        set_error(error_message, "");
        return true;
    }

    const auto retry_after_seconds
        = domain::seconds_until_resend(stored_account.verification_code_sent_at, sent_at);
    if (retry_after_seconds > 0) {
        set_error(error_message, "Please wait " + std::to_string(retry_after_seconds) + " seconds before requesting another verification code.");
        return false;
    }

    std::string verification_code;
    if (!prepare_email_verification_code(&stored_account, sent_at, &verification_code, error_message))
        return false;

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (!send_verification_email(stored_account, verification_code, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool complete_email_verification(const std::string& root_directory, const std::string& account_name, const std::string& verification_code, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    const std::string original_verification_code_hash = stored_account.verification_code_hash;
    const int original_attempt_count = stored_account.verification_attempt_count;
    const long original_last_attempt_at = stored_account.verification_last_attempt_at;
    const long original_updated_at = stored_account.updated_at;

    if (!confirm_email_verification_code(&stored_account, verification_code, verified_by, verified_at, error_message)) {
        if (stored_account.verification_code_hash != original_verification_code_hash
            || stored_account.verification_attempt_count != original_attempt_count
            || stored_account.verification_last_attempt_at != original_last_attempt_at
            || stored_account.updated_at != original_updated_at) {
            std::string persistence_error;
            if (!write_account_file(root_directory, stored_account, &persistence_error)) {
                set_error(error_message, persistence_error);
            }
        }
        return false;
    }

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool find_linked_character_owner_account_uncached(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message)
{
    if (!is_valid_character_name(character_name, error_message))
        return false;

    // Use the authoritative index when available; otherwise fall back to scanning accounts/.
    // Returning true with an empty owner name means "resolved as unlinked" (memoized by cache).
    if (account_index::is_enabled() && account_index::matches_root(root_directory)) {
        if (owner_account_name == nullptr) {
            set_error(error_message, "Owner-account output parameter must not be null.");
            return false;
        }

        owner_account_name->clear();

        std::string owner_email;
        std::string index_error;
        std::string indexed_owner_account_name;
        if (!account_index::find_owner_email_by_character(character_name, &owner_email, &index_error,
                &indexed_owner_account_name)) {
            // Empty index_error means unlinked; non-empty means the character is contested or its
            // owning record is quarantined or missing.
            if (!index_error.empty()) {
                set_error(error_message, index_error);
                return false;
            }

            set_error(error_message, "");
            return true;
        }

        // Trust the index so each character save can skip rereading account.json.
        *owner_account_name = indexed_owner_account_name;
        set_error(error_message, "");
        return true;
    }

    return find_character_owner_account(root_directory, character_name, owner_account_name, error_message);
}

bool find_linked_character_owner_account(const std::string& root_directory, const std::string& character_name, std::string* owner_account_name, std::string* error_message)
{
    // Route through the owner cache when enabled (live server); otherwise behave as the uncached
    // resolver. The cache's backing resolver is the uncached function above (no recursion).
    if (account_cache::is_enabled())
        return account_cache::find_linked_character_owner_account_cached(root_directory, character_name, owner_account_name, error_message);
    return find_linked_character_owner_account_uncached(root_directory, character_name, owner_account_name, error_message);
}

bool admin_link_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;
    if (!is_valid_character_name(character_name, error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    std::string owner_account_name;
    if (!find_character_owner_account(root_directory, character_name, &owner_account_name, error_message))
        return false;
    if (!owner_account_name.empty() && normalize_account_name(owner_account_name) != normalize_account_name(account_name)) {
        set_error(error_message, "Character is already linked to account '" + owner_account_name + "'.");
        return false;
    }

    if (!add_character_to_account(&stored_account, character_name, error_message))
        return false;

    stored_account.updated_at = updated_at;
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool is_free_of_old_player_files(const std::string& root_directory, const std::string& character_name, std::string* error_message)
{
    std::string path;
    if (!find_legacy_player_file_path(root_directory, character_name, &path, error_message))
        return false;
    if (path.empty())
        return true;

    set_error(error_message, "An old player file of this name, '" + path + "', is still there. An immortal must check it and move it away first.");
    return false;
}

bool may_take_new_name(const std::string& root_directory, const std::string& character_name, const std::string& new_character_name, std::string* error_message)
{
    // A character whose files are missing is not in the player index, so rename_char does not see it.
    const std::string normalized_new_name = normalize_account_name(new_character_name);
    std::string owner;
    std::string lookup_error;
    if (!find_character_owner_account(root_directory, normalized_new_name, &owner, &lookup_error)) {
        const std::string redacted_lookup_error = rots::account_domain::obfuscate_emails_in_text(lookup_error);
        set_error(error_message, "Whether an account already has that name could not be checked: " + redacted_lookup_error);
        return false;
    }
    if (!owner.empty()) {
        set_error(error_message, "Another account already has a character named '" + normalized_new_name + "'.");
        return false;
    }
    return is_free_of_old_player_files(root_directory, character_name, error_message);
}

namespace {

    // Removes what saving left outside the account under a name the account no longer lists. A later
    // character of that name would otherwise find its objects.
    void clear_leftover_saves(const std::string& root_directory, const std::string& character_name)
    {
        std::string error_message;
        if (!clear_account_character_runtime_support_files(root_directory, character_name, &error_message)) {
            std::fprintf(stderr, "SYSERR: Files of '%s' were left behind: %s\n", character_name.c_str(), error_message.c_str());
        }
    }

} // namespace

bool admin_rename_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const std::string& new_character_name, long updated_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;
    if (!is_valid_character_name(character_name, error_message))
        return false;
    if (!validate_identifier_for_path(new_character_name, "New character name", error_message))
        return false;

    const std::string normalized_character_name = normalize_account_name(character_name);
    const std::string normalized_new_name = normalize_account_name(new_character_name);
    if (normalized_character_name == normalized_new_name) {
        set_error(error_message, "The new character name is the same as the old one.");
        return false;
    }

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    if (!account_has_character(stored_account, normalized_character_name)) {
        set_error(error_message, "Character is not linked to this account.");
        return false;
    }
    if (account_has_character(stored_account, normalized_new_name)) {
        set_error(error_message, "This account already has a character named '" + normalized_new_name + "'.");
        return false;
    }

    if (!validate_account_owned_character_path(stored_account, normalized_character_name, error_message))
        return false;
    if (!validate_account_owned_object_path(stored_account, normalized_character_name, error_message))
        return false;
    if (!validate_account_owned_exploits_path(stored_account, normalized_character_name, error_message))
        return false;

    struct StagedMove {
        std::string from;
        std::string to;
        const char* label = "";
        // Character JSON is mandatory; object and exploit files may legitimately be absent.
        bool required = false;
        bool moved = false;
    };

    // Derive both source and destination paths from stored_account directly so both ends use the
    // same account directory (new names have no link entry yet and fall through to default names).
    std::vector<StagedMove> staged_moves = {
        { resolved_character_path(stored_account, root_directory, normalized_character_name),
            resolved_character_path(stored_account, root_directory, normalized_new_name),
            "account character file", true, false },
        { resolved_object_path(stored_account, root_directory, normalized_character_name),
            resolved_object_path(stored_account, root_directory, normalized_new_name),
            "account object file", false, false },
        { resolved_exploits_path(stored_account, root_directory, normalized_character_name),
            resolved_exploits_path(stored_account, root_directory, normalized_new_name),
            "account exploits file", false, false }
    };

    // Refuse if any destination file already exists (e.g., leftovers from an interrupted rename).
    for (const StagedMove& staged_move : staged_moves) {
        struct stat file_info { };
        if (stat(staged_move.to.c_str(), &file_info) == 0) {
            set_error(error_message, std::string("Refusing to rename: a ") + staged_move.label + " already exists at '" + staged_move.to + "'.");
            return false;
        }
    }

    // A character that is not converted yet has only its old file; the move below refuses it.
    if (path_exists(staged_moves.front().from) && !may_take_new_name(root_directory, normalized_character_name, normalized_new_name, error_message))
        return false;

    // Until account.json is saved, a boot that finds this record puts the files back.
    if (!record_rename_started(root_directory, stored_account, normalized_character_name, normalized_new_name, error_message))
        return false;

    auto undo_staged_moves = [&]() {
        bool all_undone = true;
        for (auto it = staged_moves.rbegin(); it != staged_moves.rend(); ++it) {
            if (!it->moved)
                continue;
            if (std::rename(it->to.c_str(), it->from.c_str()) != 0) {
                std::fprintf(stderr, "SYSERR: Failed to undo staged account rename '%s' -> '%s': %s\n",
                    it->from.c_str(), it->to.c_str(), std::strerror(errno));
                all_undone = false;
            }
        }
        // The record stays while a file is out of place, so that the next boot tries again.
        if (all_undone)
            record_rename_ended(root_directory, stored_account);
    };

    for (StagedMove& staged_move : staged_moves) {
        struct stat file_info { };
        if (stat(staged_move.from.c_str(), &file_info) != 0) {
            // Skip missing optional files; fail if the required character JSON is absent (path
            // validation above checks only filename shape, not file existence).
            if (errno == ENOENT && !staged_move.required)
                continue;

            if (errno == ENOENT)
                set_error(error_message, std::string("Refusing to rename: the ") + staged_move.label + " '" + staged_move.from + "' is not there.");
            else
                set_error(error_message, std::string("Failed to inspect ") + staged_move.label + " '" + staged_move.from + "': " + std::strerror(errno));
            undo_staged_moves();
            return false;
        }

        if (std::rename(staged_move.from.c_str(), staged_move.to.c_str()) != 0) {
            set_error(error_message, std::string("Failed to move ") + staged_move.label + " '" + staged_move.from + "' to '" + staged_move.to + "': " + std::strerror(errno));
            undo_staged_moves();
            return false;
        }
        staged_move.moved = true;
    }

    AccountData updated_account = stored_account;
    for (std::string& listed_character : updated_account.characters) {
        if (normalize_account_name(listed_character) == normalized_character_name)
            listed_character = normalized_new_name;
    }
    for (AccountData::CharacterLinkReference& link : updated_account.character_links) {
        if (normalize_account_name(link.character_name) != normalized_character_name)
            continue;
        link.character_name = normalized_new_name;
        link.character_path = normalized_new_name + rots::storage_keys::CHARACTER_SUFFIX;
        link.object_path = normalized_new_name + rots::storage_keys::INVENTORY_SUFFIX;
        link.exploits_path = normalized_new_name + rots::storage_keys::EXPLOITS_SUFFIX;
    }
    updated_account.updated_at = updated_at;

    // Commit account.json last: undo moved files only if the record was not committed. Once
    // committed, post-commit retirement failures leave stale copies rather than a broken character.
    bool record_committed = false;
    std::string write_error;
    if (!write_account_file(root_directory, updated_account, &write_error, &record_committed)) {
        if (!record_committed) {
            set_error(error_message, write_error);
            undo_staged_moves();
            return false;
        }

        std::fprintf(stderr, "SYSERR: Renamed character '%s' to '%s' on account '%s', but the account write did not finish cleanly: %s\n",
            normalized_character_name.c_str(), normalized_new_name.c_str(), account_name.c_str(), write_error.c_str());
    }
    record_rename_ended(root_directory, stored_account);
    clear_leftover_saves(root_directory, normalized_character_name);

    if (account)
        *account = updated_account;

    set_error(error_message, "");
    return true;
}

bool admin_link_and_migrate_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, CharacterMigrationData* migration, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message)) {
        return false;
    }

    if (!is_valid_character_name(character_name, error_message)) {
        return false;
    }

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message)) {
        return false;
    }

    const bool already_linked = account_has_character(stored_account, character_name);
    const bool newly_linked = !already_linked;

    // Refuse overwriting an existing account-native character file (even if orphaned while unlinked).
    bool account_character_exists = false;
    if (!inspect_account_character_file(root_directory, account_name, character_name, &account_character_exists, error_message)) {
        return false;
    }

    if (account_character_exists) {
        set_error(error_message, "Character is already migrated to account storage.");
        return false;
    }

    if (newly_linked) {
        std::string owner_account_name;
        if (!find_character_owner_account(root_directory, character_name, &owner_account_name, error_message)) {
            return false;
        }

        if (!owner_account_name.empty() && normalize_account_name(owner_account_name) != normalize_account_name(account_name)) {
            set_error(error_message, "Character is already linked to account '" + owner_account_name + "'.");
            return false;
        }
    }

    std::string player_file_path;
    if (!resolve_legacy_player_file_path(root_directory, character_name, &player_file_path, error_message)) {
        return false;
    }

    std::string stale_flat_player_file_path;
    const std::string canonical_player_file_path = legacy_player_file_path(root_directory, character_name);
    if (player_file_path != canonical_player_file_path && path_exists(canonical_player_file_path)) {
        stale_flat_player_file_path = canonical_player_file_path;
    }

    StagedLegacyMigration staged;
    const std::string object_file_path = legacy_object_file_path(root_directory, character_name);
    const std::string exploits_file_path = legacy_exploits_file_path(root_directory, character_name);
    if (!stage_and_verify_legacy_migration(root_directory, account_name, character_name,
            player_file_path, stale_flat_player_file_path,
            object_file_path, exploits_file_path,
            updated_at, staged, error_message)) {
        return false;
    }

    AccountData committed_account = stored_account;
    if (newly_linked) {
        if (!add_character_to_account(&committed_account, character_name, error_message)) {
            const legacy_archive::ArchiveStatus released
                = legacy_archive::release_reserved_bundle(staged.reserved_bundle);
            if (!released) {
                const legacy_archive::ArchiveFailure& release_failure = *released.error();
                const std::string redacted_release
                    = rots::account_domain::obfuscate_emails_in_text(release_failure.message);
                std::fprintf(stderr,
                    "SYSERR: Failed to release reserved archive bundle for '%s' (account '%s'): %s\n",
                    character_name.c_str(), account_name.c_str(), redacted_release.c_str());
            }
            roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
            return false;
        }

        committed_account.updated_at = updated_at;
        bool record_committed = false;
        std::string write_error;
        if (!write_account_file(root_directory, committed_account, &write_error, &record_committed)) {
            const std::string redacted_write_error = rots::account_domain::obfuscate_emails_in_text(write_error);
            if (!record_committed) {
                if (redacted_write_error.empty()) {
                    set_error(error_message, "Failed to save account record before archiving legacy files.");
                    std::fprintf(stderr,
                        "SYSERR: Failed to write account '%s' before archiving '%s'; aborting migration with legacy files intact.\n",
                        account_name.c_str(), character_name.c_str());
                } else {
                    set_error(error_message,
                        "Failed to save account record before archiving legacy files: " + redacted_write_error);
                    std::fprintf(stderr,
                        "SYSERR: Failed to write account '%s' before archiving '%s' (%s); aborting migration with legacy files intact.\n",
                        account_name.c_str(), character_name.c_str(), redacted_write_error.c_str());
                }

                const legacy_archive::ArchiveStatus released
                    = legacy_archive::release_reserved_bundle(staged.reserved_bundle);
                if (!released) {
                    const legacy_archive::ArchiveFailure& release_failure = *released.error();
                    const std::string redacted_release
                        = rots::account_domain::obfuscate_emails_in_text(release_failure.message);
                    std::fprintf(stderr,
                        "SYSERR: Failed to release reserved archive bundle for '%s' (account '%s'): %s\n",
                        character_name.c_str(), account_name.c_str(), redacted_release.c_str());
                }
                roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
                return false;
            }

            if (redacted_write_error.empty()) {
                std::fprintf(stderr, "SYSERR: Linked character '%s' on account '%s', but post-commit account cleanup did not finish cleanly.\n",
                    character_name.c_str(), account_name.c_str());
            } else {
                std::fprintf(stderr, "SYSERR: Linked character '%s' on account '%s', but post-commit account cleanup did not finish cleanly: %s\n",
                    character_name.c_str(), account_name.c_str(), redacted_write_error.c_str());
            }
        }
    }

    bool archive_rolled_back_cleanly = true;
    std::string archive_error;
    if (!finalize_staged_legacy_migration(root_directory, account_name, character_name, staged, &archive_error, &archive_rolled_back_cleanly)) {
        if (!archive_rolled_back_cleanly || !legacy_originals_are_intact(staged)) {
            // Never unlink the account copy while any legacy original is missing or stuck in the archive.
            std::fprintf(stderr,
                "SYSERR: Keeping account link and account-native files for '%s' (account '%s') because legacy archive rollback did not complete.\n",
                character_name.c_str(), account_name.c_str());
            const std::string fallback_note = retire_remaining_legacy_files_for_retained_link(
                root_directory, account_name, character_name, updated_at, staged);
            set_error(error_message,
                archive_error + " Account link and account-native files were retained because archive rollback did not complete." + fallback_note);
            return false;
        }

        if (newly_linked) {
            bool revert_committed = false;
            std::string revert_error;
            const bool reverted = write_account_file(root_directory, stored_account, &revert_error, &revert_committed);
            const std::string redacted_revert_error = rots::account_domain::obfuscate_emails_in_text(revert_error);
            if (reverted || revert_committed) {
                if (!reverted && revert_committed) {
                    if (redacted_revert_error.empty()) {
                        std::fprintf(stderr,
                            "SYSERR: Reverted account '%s' after archive failure for '%s', but post-commit account cleanup did not finish cleanly.\n",
                            account_name.c_str(), character_name.c_str());
                    } else {
                        std::fprintf(stderr,
                            "SYSERR: Reverted account '%s' after archive failure for '%s', but post-commit account cleanup did not finish cleanly: %s\n",
                            account_name.c_str(), character_name.c_str(), redacted_revert_error.c_str());
                    }
                }

                roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
                set_error(error_message, archive_error);
            } else {
                if (redacted_revert_error.empty()) {
                    std::fprintf(stderr,
                        "SYSERR: Failed to revert account '%s' after archive failure for '%s'; keeping account-native files so the character is not stranded.\n",
                        account_name.c_str(), character_name.c_str());
                } else {
                    std::fprintf(stderr,
                        "SYSERR: Failed to revert account '%s' after archive failure for '%s' (%s); keeping account-native files so the character is not stranded.\n",
                        account_name.c_str(), character_name.c_str(), redacted_revert_error.c_str());
                }

                const std::string fallback_note = retire_remaining_legacy_files_for_retained_link(
                    root_directory, account_name, character_name, updated_at, staged);
                if (redacted_revert_error.empty()) {
                    set_error(error_message,
                        archive_error + " Failed to revert the account link; account-native files were retained." + fallback_note);
                } else {
                    set_error(error_message,
                        archive_error + " Failed to revert the account link (" + redacted_revert_error + "); account-native files were retained." + fallback_note);
                }
            }
        } else {
            roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
            set_error(error_message, archive_error);
        }

        return false;
    }

    if (account) {
        *account = committed_account;
    }

    if (migration) {
        *migration = staged.snapshot;
    }

    set_error(error_message, "");
    return true;
}

bool admin_block_account(const std::string& root_directory, const std::string& account_name, const std::string& blocked_by, const std::string& block_reason, long blocked_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    block_account(&stored_account, blocked_by, block_reason, blocked_at);
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool admin_verify_email(const std::string& root_directory, const std::string& account_name, const std::string& verified_by, long verified_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    verify_email(&stored_account, verified_by, verified_at);
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool admin_unverify_email(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    unverify_email(&stored_account);
    stored_account.updated_at = updated_at;
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool admin_unblock_account(const std::string& root_directory, const std::string& account_name, long updated_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    unblock_account(&stored_account);
    stored_account.updated_at = updated_at;
    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool admin_reset_password(const std::string& root_directory, const std::string& account_name, const std::string& new_password, const std::string& reset_by, long reset_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    if (!reset_account_password(&stored_account, new_password, reset_by, reset_at, error_message))
        return false;

    if (!write_account_file(root_directory, stored_account, error_message))
        return false;

    if (account)
        *account = stored_account;

    set_error(error_message, "");
    return true;
}

bool admin_delete_linked_character(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long updated_at, AccountData* account, std::string* error_message)
{
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;
    if (!is_valid_character_name(character_name, error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    const std::string normalized_character_name = normalize_account_name(character_name);
    if (!account_has_character(stored_account, normalized_character_name)) {
        set_error(error_message, "Character is not linked to this account.");
        return false;
    }

    if (!validate_account_owned_character_path(stored_account, normalized_character_name, error_message))
        return false;
    if (!validate_account_owned_object_path(stored_account, normalized_character_name, error_message))
        return false;
    if (!validate_account_owned_exploits_path(stored_account, normalized_character_name, error_message))
        return false;

    const std::string character_path = resolved_character_path(stored_account, root_directory, normalized_character_name);
    const std::string object_path = resolved_object_path(stored_account, root_directory, normalized_character_name);
    const std::string exploits_path = resolved_exploits_path(stored_account, root_directory, normalized_character_name);

    // A character that is listed but not converted yet has only its old file, and is let go with it.
    const bool is_converted = path_exists(character_path);
    if (is_converted && !is_free_of_old_player_files(root_directory, normalized_character_name, error_message))
        return false;

    struct StagedRemoval {
        std::string original_path;
        std::string staged_path;
        const char* label = "";
        bool existed = false;
    };

    // Stage first to hide the character if delete stops early; undo_delete() restores it last.
    std::vector<StagedRemoval> staged_removals = {
        { character_path, character_path + DELETE_PENDING_SUFFIX, "account character file", false },
        { object_path, object_path + DELETE_PENDING_SUFFIX, "account object file", false },
        { exploits_path, exploits_path + DELETE_PENDING_SUFFIX, "account exploits file", false }
    };

    auto stage_file_removal = [&](StagedRemoval* staged_removal) -> bool {
        struct stat file_info { };
        if (stat(staged_removal->original_path.c_str(), &file_info) != 0) {
            if (errno == ENOENT) {
                staged_removal->existed = false;
                return true;
            }

            set_error(error_message, std::string("Failed to inspect ") + staged_removal->label + " '" + staged_removal->original_path + "': " + std::strerror(errno));
            return false;
        }

        staged_removal->existed = true;
        if (std::remove(staged_removal->staged_path.c_str()) != 0 && errno != ENOENT) {
            set_error(error_message, std::string("Failed to prepare staged removal for ") + staged_removal->label + " '" + staged_removal->original_path + "': " + std::strerror(errno));
            return false;
        }

        if (std::rename(staged_removal->original_path.c_str(), staged_removal->staged_path.c_str()) != 0) {
            set_error(error_message, std::string("Failed to stage ") + staged_removal->label + " '" + staged_removal->original_path + "' for deletion: " + std::strerror(errno));
            return false;
        }

        return true;
    };

    auto restore_staged_removals = [&]() {
        for (auto it = staged_removals.rbegin(); it != staged_removals.rend(); ++it) {
            if (!it->existed)
                continue;
            if (std::rename(it->staged_path.c_str(), it->original_path.c_str()) != 0) {
                std::fprintf(stderr, "SYSERR: Failed to restore staged account deletion path '%s': %s\n",
                    it->original_path.c_str(), std::strerror(errno));
            }
        }
    };

    for (StagedRemoval& staged_removal : staged_removals) {
        if (!stage_file_removal(&staged_removal)) {
            restore_staged_removals();
            return false;
        }
    }

    AccountData updated_account = stored_account;
    updated_account.characters.erase(std::remove(updated_account.characters.begin(), updated_account.characters.end(), normalized_character_name),
        updated_account.characters.end());
    updated_account.character_links.erase(
        std::remove_if(updated_account.character_links.begin(), updated_account.character_links.end(),
            [&](const AccountData::CharacterLinkReference& link) { return link.character_name == normalized_character_name; }),
        updated_account.character_links.end());
    updated_account.updated_at = updated_at;

    // Restore staged files only if account.json was not committed; once committed, restoring files
    // or returning false would disagree with the record and discard the caller's archive.
    bool record_committed = false;
    std::string write_error;
    if (!write_account_file(root_directory, updated_account, &write_error, &record_committed)) {
        if (!record_committed) {
            set_error(error_message, write_error);
            restore_staged_removals();
            return false;
        }

        std::fprintf(stderr, "SYSERR: Deleted character '%s' from account '%s', but the account write did not finish cleanly: %s\n",
            normalized_character_name.c_str(), account_name.c_str(), write_error.c_str());
    }

    // Best-effort cleanup after commit; failing to unlink a staged copy does not fail deletion.
    for (const StagedRemoval& staged_removal : staged_removals) {
        if (!staged_removal.existed)
            continue;
        if (std::remove(staged_removal.staged_path.c_str()) != 0 && errno != ENOENT) {
            std::fprintf(stderr, "SYSERR: Failed to remove staged %s '%s': %s\n",
                staged_removal.label, staged_removal.staged_path.c_str(), std::strerror(errno));
        }
    }
    if (is_converted)
        clear_leftover_saves(root_directory, normalized_character_name);

    if (account)
        *account = updated_account;

    set_error(error_message, "");
    return true;
}

} // namespace account
