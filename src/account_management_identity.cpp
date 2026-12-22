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
    const std::string trimmed_name = trim_copy(account_name);
    return ascii::to_lower_copy(trimmed_name);
}

std::string normalize_email(const std::string& email)
{
    const std::string trimmed_email = trim_copy(email);
    return ascii::to_lower_copy(trimmed_email);
}

bool is_valid_account_name(const std::string& account_name, std::string* error_message)
{
    const std::string normalized_name = normalize_account_name(account_name);
    if (normalized_name.length() < MIN_ACCOUNT_NAME_LENGTH) {
        set_error(error_message, "Account names must be at least 3 characters long.");
        return false;
    }

    if (normalized_name.length() > MAX_ACCOUNT_NAME_LENGTH) {
        set_error(error_message, "Account names must be 20 characters or fewer.");
        return false;
    }

    for (char character : normalized_name) {
        if (!std::isalnum(static_cast<unsigned char>(character)) && character != '_' && character != '-') {
            set_error(error_message, "Account names may only contain letters, numbers, '-' and '_'.");
            return false;
        }
    }

    set_error(error_message, "");
    return true;
}

// Validates path components for existing/legacy characters; new-character minimum length is
// enforced separately by valid_name() in ban.cpp.
bool is_valid_character_name(const std::string& character_name, std::string* error_message)
{
    const std::string normalized_name = normalize_account_name(character_name);
    if (normalized_name.empty()) {
        set_error(error_message, "Character names must not be empty.");
        return false;
    }

    if (normalized_name.length() > MAX_ACCOUNT_NAME_LENGTH) {
        set_error(error_message, "Character names must be 20 characters or fewer.");
        return false;
    }

    for (char character : normalized_name) {
        if (!std::isalnum(static_cast<unsigned char>(character)) && character != '_' && character != '-') {
            set_error(error_message, "Character names may only contain letters, numbers, '-' and '_'.");
            return false;
        }
    }

    set_error(error_message, "");
    return true;
}

bool is_valid_email(const std::string& email, std::string* error_message)
{
    const std::string normalized_email = normalize_email(email);
    // Check length on the normalized form first (see MAX_EMAIL_LENGTH for the path-length bound).
    if (normalized_email.length() > static_cast<size_t>(MAX_EMAIL_LENGTH)) {
        set_error(error_message, "Email addresses must be " + std::to_string(MAX_EMAIL_LENGTH) + " characters or fewer.");
        return false;
    }

    const size_t at_position = normalized_email.find('@');
    if (normalized_email.empty() || at_position == std::string::npos || at_position == 0 || at_position + 1 >= normalized_email.length()) {
        set_error(error_message, "Email addresses must contain text before and after '@'.");
        return false;
    }

    for (char character : normalized_email) {
        if (std::iscntrl(static_cast<unsigned char>(character)) || std::isspace(static_cast<unsigned char>(character))) {
            set_error(error_message, "Email addresses may not contain whitespace or control characters.");
            return false;
        }
    }

    if (normalized_email.find(',', at_position) != std::string::npos || normalized_email.find(';', at_position) != std::string::npos) {
        set_error(error_message, "Email addresses must contain exactly one recipient address.");
        return false;
    }

    const std::string local_part = normalized_email.substr(0, at_position);
    const std::string domain_part = normalized_email.substr(at_position + 1);
    if (domain_part.find('.') == std::string::npos) {
        set_error(error_message, "Email addresses must include a domain like 'example.com'.");
        return false;
    }

    auto is_valid_local_character = [](char character) {
        return std::isalnum(static_cast<unsigned char>(character))
            || character == '.'
            || character == '_'
            || character == '%'
            || character == '+'
            || character == '-';
    };

    auto is_valid_domain_character = [](char character) {
        return std::isalnum(static_cast<unsigned char>(character))
            || character == '.'
            || character == '-';
    };

    if (local_part.front() == '.' || local_part.back() == '.' || domain_part.front() == '.' || domain_part.back() == '.') {
        set_error(error_message, "Email addresses may not start or end a section with '.'.");
        return false;
    }

    if (local_part.find("..") != std::string::npos || domain_part.find("..") != std::string::npos) {
        set_error(error_message, "Email addresses may not contain repeated '.'.");
        return false;
    }

    for (char character : local_part) {
        if (!is_valid_local_character(character)) {
            set_error(error_message, "Email addresses contain unsupported characters.");
            return false;
        }
    }

    for (char character : domain_part) {
        if (!is_valid_domain_character(character)) {
            set_error(error_message, "Email addresses contain unsupported characters.");
            return false;
        }
    }

    set_error(error_message, "");
    return true;
}

bool is_valid_password(const std::string& password, std::string* error_message)
{
    if (static_cast<int>(password.length()) < MIN_PASSWORD_LENGTH) {
        set_error(error_message, "Passwords must be at least 8 characters long.");
        return false;
    }

    bool has_uppercase = false;
    bool has_lowercase = false;
    bool has_number = false;

    for (char character : password) {
        const unsigned char normalized_character = static_cast<unsigned char>(character);
        has_uppercase = has_uppercase || std::isupper(normalized_character);
        has_lowercase = has_lowercase || std::islower(normalized_character);
        has_number = has_number || std::isdigit(normalized_character);
    }

    if (!has_uppercase) {
        set_error(error_message, "Passwords must include at least one uppercase letter.");
        return false;
    }

    if (!has_lowercase) {
        set_error(error_message, "Passwords must include at least one lowercase letter.");
        return false;
    }

    if (!has_number) {
        set_error(error_message, "Passwords must include at least one number.");
        return false;
    }

    set_error(error_message, "");
    return true;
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

    AccountData new_account;
    new_account.account_name = normalize_account_name(account_name);
    new_account.normalized_email = normalize_email(email);
    new_account.created_at = created_at;
    new_account.updated_at = created_at;
    new_account.email_verified = false;
    new_account.blocked = false;

    if (!generate_password_credentials(password, &new_account.password_hash, &new_account.password_salt, error_message))
        return false;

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

    std::string verification_salt;
    if (!generate_hash_for_secret(generated_code, &account->verification_code_hash, &verification_salt, error_message))
        return false;

    account->verification_code_sent_at = sent_at;
    account->verification_code_expires_at = sent_at + EMAIL_VERIFICATION_WINDOW_SECONDS;
    account->verification_attempt_count = 0;
    account->verification_last_attempt_at = 0;
    account->updated_at = sent_at;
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

    const std::string trimmed_code = trim_copy(verification_code);
    if (trimmed_code.empty()) {
        set_error(error_message, "Verification code must not be empty.");
        return false;
    }

    if (account->email_verified) {
        set_error(error_message, "");
        return true;
    }

    if (account->verification_code_hash.empty() || account->verification_code_expires_at == 0) {
        set_error(error_message, "No email verification code is currently pending.");
        return false;
    }

    if (verified_at > account->verification_code_expires_at) {
        set_error(error_message, "That verification code has expired.");
        return false;
    }

    if (!verify_password(trimmed_code, account->verification_code_hash)) {
        ++account->verification_attempt_count;
        account->verification_last_attempt_at = verified_at;
        account->updated_at = verified_at;
        if (account->verification_attempt_count >= MAX_EMAIL_VERIFICATION_ATTEMPTS) {
            account->verification_code_hash.clear();
            account->verification_code_expires_at = 0;
            set_error(error_message, "Too many invalid verification attempts. Please request a new verification code.");
            return false;
        }

        set_error(error_message, "That verification code is invalid.");
        return false;
    }

    verify_email(account, verified_by, verified_at);
    set_error(error_message, "");
    return true;
}

void verify_email(AccountData* account, const std::string& verified_by, long verified_at)
{
    if (account == nullptr)
        return;

    account->email_verified = true;
    account->email_verified_by = verified_by;
    account->email_verified_at = verified_at;
    account->verification_code_hash.clear();
    account->verification_code_sent_at = 0;
    account->verification_code_expires_at = 0;
    account->verification_attempt_count = 0;
    account->verification_last_attempt_at = 0;
    account->updated_at = verified_at;
}

void unverify_email(AccountData* account)
{
    if (account == nullptr)
        return;

    account->email_verified = false;
    account->email_verified_by.clear();
    account->email_verified_at = 0;
    account->verification_code_hash.clear();
    account->verification_code_sent_at = 0;
    account->verification_code_expires_at = 0;
    account->verification_attempt_count = 0;
    account->verification_last_attempt_at = 0;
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

    const std::string trimmed_selection = trim_copy(character_name);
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

    account->blocked = true;
    account->blocked_by = blocked_by;
    account->block_reason = block_reason;
    account->blocked_at = blocked_at;
    account->updated_at = blocked_at;
}

void unblock_account(AccountData* account)
{
    if (account == nullptr)
        return;

    account->blocked = false;
    account->block_reason.clear();
    account->blocked_by.clear();
    account->blocked_at = 0;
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

    account->password_hash = password_hash;
    account->password_salt = password_salt;
    account->password_reset_by = reset_by;
    account->password_reset_at = reset_at;
    account->updated_at = reset_at;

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
    for (int sequence_number = 0; sequence_number < 1000; ++sequence_number) {
        const std::string candidate_name = make_account_name_candidate_from_email(normalized_email, sequence_number);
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

// Keeps only printable ASCII (0x20-0x7E) from attacker-controlled reverse-DNS host strings and
// caps length at MAX_FAILED_LOGIN_HOST_LENGTH before storing or displaying them.
std::string sanitize_failed_login_host(const std::string& host)
{
    std::string sanitized;
    sanitized.reserve(host.size());
    for (const char raw_character : host) {
        const unsigned char character = static_cast<unsigned char>(raw_character);
        if (character < 0x20 || character > 0x7e)
            continue;
        sanitized.push_back(raw_character);
        if (sanitized.size() >= static_cast<size_t>(MAX_FAILED_LOGIN_HOST_LENGTH))
            break;
    }
    return sanitized;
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

    ++stored_account.failed_login_count;
    stored_account.failed_login_last_at = attempted_at;
    stored_account.failed_login_last_host = sanitize_failed_login_host(host);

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

    if (stored_account.failed_login_count == 0 && stored_account.failed_login_last_at == 0
        && stored_account.failed_login_last_host.empty()) {
        set_error(error_message, "");
        return true;
    }

    stored_account.failed_login_count = 0;
    stored_account.failed_login_last_at = 0;
    stored_account.failed_login_last_host.clear();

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
        *code_expires_at = sent_at + PASSWORD_RESET_WINDOW_SECONDS;

    if (!is_valid_email(email, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    AccountData stored_account;
    if (!find_account_by_email_internal(root_directory, email, &stored_account, nullptr)) {
        set_error(error_message, "");
        return true;
    }

    if (stored_account.password_reset_code_sent_at != 0
        && sent_at < stored_account.password_reset_code_sent_at + PASSWORD_RESET_RESEND_COOLDOWN_SECONDS) {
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

    std::string reset_salt;
    if (!generate_hash_for_secret(generated_code, &stored_account.password_reset_code_hash, &reset_salt, error_message))
        return false;

    stored_account.password_reset_code_sent_at = sent_at;
    stored_account.password_reset_code_expires_at = sent_at + PASSWORD_RESET_WINDOW_SECONDS;
    stored_account.password_reset_attempt_count = 0;
    stored_account.updated_at = sent_at;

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

    if (stored_account->password_reset_code_hash.empty() || stored_account->password_reset_code_expires_at == 0) {
        set_error(error_message, "That reset code is invalid.");
        return false;
    }

    if (attempted_at > stored_account->password_reset_code_expires_at) {
        set_error(error_message, "That reset code has expired.");
        return false;
    }

    const std::string trimmed_code = trim_copy(reset_code);
    if (trimmed_code.empty() || !verify_password(trimmed_code, stored_account->password_reset_code_hash)) {
        ++stored_account->password_reset_attempt_count;
        stored_account->updated_at = attempted_at;

        const bool exhausted = stored_account->password_reset_attempt_count >= MAX_PASSWORD_RESET_ATTEMPTS;
        if (exhausted) {
            // Clear the code at the cap but keep password_reset_code_sent_at so cooldown holds.
            stored_account->password_reset_code_hash.clear();
            stored_account->password_reset_code_expires_at = 0;
        }

        // Best-effort persistence of failed attempts; caller disconnects on this error regardless.
        const bool write_succeeded = write_account_file(root_directory, *stored_account, nullptr);
        (void)write_succeeded;
        set_error(error_message, exhausted ? "Too many invalid reset codes." : "That reset code is invalid.");
        return false;
    }

    set_error(error_message, "");
    return true;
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

    if (!reset_account_password(&stored_account, new_password, "forgot-password", reset_at, error_message))
        return false;

    stored_account.password_reset_code_hash.clear();
    stored_account.password_reset_code_sent_at = 0;
    stored_account.password_reset_code_expires_at = 0;
    stored_account.password_reset_attempt_count = 0;

    // Receiving the code proves control of the address, which also unsticks an account that never
    // finished verification.
    if (!stored_account.email_verified)
        verify_email(&stored_account, "forgot-password", reset_at);

    // These failures were the player's own, on the way to this reset; leaving them would greet them
    // with a warning about themselves.
    stored_account.failed_login_count = 0;
    stored_account.failed_login_last_at = 0;
    stored_account.failed_login_last_host.clear();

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

    if (stored_account.verification_code_sent_at != 0
        && sent_at < stored_account.verification_code_sent_at + EMAIL_VERIFICATION_RESEND_COOLDOWN_SECONDS) {
        const long retry_after_seconds = (stored_account.verification_code_sent_at + EMAIL_VERIFICATION_RESEND_COOLDOWN_SECONDS) - sent_at;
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
    // Bug: checks account_has_character on this account only; does not verify whether
    // normalized_new_name is already linked to another account. rename_char's player_table check
    // (db.cpp) covers indexed characters only.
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

    auto undo_staged_moves = [&]() {
        for (auto it = staged_moves.rbegin(); it != staged_moves.rend(); ++it) {
            if (!it->moved)
                continue;
            if (std::rename(it->to.c_str(), it->from.c_str()) != 0) {
                std::fprintf(stderr, "SYSERR: Failed to undo staged account rename '%s' -> '%s': %s\n",
                    it->from.c_str(), it->to.c_str(), std::strerror(errno));
            }
        }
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
        link.character_path = normalized_new_name + ".character.json";
        link.object_path = normalized_new_name + ".objects.json";
        link.exploits_path = normalized_new_name + ".exploits.json";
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
            std::string release_error;
            legacy_archive::release_reserved_bundle(staged.reserved_bundle, &release_error);
            if (!release_error.empty()) {
                std::fprintf(stderr,
                    "SYSERR: Failed to release reserved archive bundle for '%s' (account '%s').\n",
                    character_name.c_str(), account_name.c_str());
            }
            roll_back_account_native_outputs_if_safe(root_directory, account_name, character_name, staged);
            return false;
        }

        committed_account.updated_at = updated_at;
        bool record_committed = false;
        std::string write_error;
        if (!write_account_file(root_directory, committed_account, &write_error, &record_committed)) {
            const std::string redacted_write_error = obfuscate_account_emails_in_error(write_error);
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

                std::string release_error;
                legacy_archive::release_reserved_bundle(staged.reserved_bundle, &release_error);
                if (!release_error.empty()) {
                    const std::string redacted_release = obfuscate_account_emails_in_error(release_error);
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
            const std::string redacted_revert_error = obfuscate_account_emails_in_error(revert_error);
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

    struct StagedRemoval {
        std::string original_path;
        std::string staged_path;
        const char* label = "";
        bool existed = false;
    };

    std::vector<StagedRemoval> staged_removals = {
        { character_path, character_path + ".delete-pending", "account character file", false },
        { object_path, object_path + ".delete-pending", "account object file", false },
        { exploits_path, exploits_path + ".delete-pending", "account exploits file", false }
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

    if (account)
        *account = updated_account;

    set_error(error_message, "");
    return true;
}
