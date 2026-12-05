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

// An EXISTING character's name, as the account layer stores it and builds paths from it. No
// 3-character minimum: live data still holds legacy characters from before that rule (Ao, El, Pi,
// ...), and linking them must not fail on length. New names are held to MIN_NAME_LENGTH by
// valid_name (ban.cpp) before they ever reach here; this only guards the path component.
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
    // First, so an absurd address is refused for its length rather than for whichever shape rule it
    // happens to trip. The normalized form is the one checked because that is the one stored and
    // composed into paths -- see MAX_EMAIL_LENGTH for why a path component needs a bound at all.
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
        // The SAME ordered list the roster rendered, so row N always selects the character shown
        // at row N. Deriving an order here independently is what would reintroduce the PR #289
        // class of bug.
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

    // By name, the active filter is deliberately ignored: a filter narrows what is LISTED, it must
    // never make one of the player's own characters unreachable. Resolved against the SAME ordered
    // list as the numeric path (filter neutralised to None), so "reachable by name" means exactly
    // "would be listed if no filter were active" -- not a separately-derived insertion-order scan,
    // which would disagree with ordered_roster_indices' sort-then-cap under any non-Account sort on
    // an account over the display cap (PR #289 again, this time on the name path).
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

    // The same guard create_account_for_email applies, deliberately duplicated rather than left to
    // that one caller. This function is public header API, and the quarantine shape it protects
    // against is one account_storage_contains_unreadable_records below cannot see: a record whose
    // stored email disagrees with the directory it is filed under parses perfectly, so only the
    // index knows it is unusable. Without this, a future direct caller would create a fresh account
    // straight over a real player's record. Reached today only via create_account_for_email, whose
    // own guard has already refused, so this changes no live behaviour.
    // An address the index already holds is TAKEN, whether or not its record still reads. Without
    // this, a record that went unreadable after boot fails find_account_by_email_internal's read, the
    // address reads as free, and a second record is written at the same email -- which the next boot
    // sees as two records disputing one address and refuses permanently. The write-time
    // "Existing account file could not be read safely." guard does not cover it: that inspects the
    // DIRECTORY path, and a legacy flat record has nothing there.
    if (account_index_is_authoritative_for(root_directory)) {
        std::string occupied_path;
        // is_contested_email as well as the lookup: find_path_by_email refuses a DISPUTED address
        // exactly the way it refuses an absent one, so the lookup alone reads two records fighting
        // over an address as nobody holding it. find_account_by_email_internal below refuses for
        // the same reason and its caller only asks whether one was FOUND, so without this a third
        // record gets written at an address that already has two.
        if (account_index::find_path_by_email(email, &occupied_path, nullptr)
            || account_index::is_contested_email(email)) {
            set_error(error_message, "An account already exists for that email address.");
            return false;
        }
    }

    // NOT gated on the index being authoritative. Boot switches the index off for LOOKUPS the moment
    // a bucket cannot be read -- which is precisely when these reservations matter most, because the
    // scan that replaces it cannot see into that bucket either. What boot could not read stays
    // recorded regardless of whether the index is answering queries.
    if (account_index::is_quarantined(email) || email_bucket_is_quarantined(root_directory, email)) {
        set_error(error_message, "That email address cannot be used right now.");
        return false;
    }

    // The quadratic this whole index exists to remove; see create_account_for_email for the
    // reasoning, which applies identically here.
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

    // A quarantined record's lookup below fails the same way an unused address does (see
    // find_account_by_email_internal's nullptr error_message), which would otherwise read as "this
    // address is free" and let a new account overwrite a real player's unparseable-but-real record.
    // Guarded the same way as the resolver fast paths: the index only speaks for the tree it was
    // built against.
    // An address the index already holds is TAKEN, whether or not its record still reads. Without
    // this, a record that went unreadable after boot fails find_account_by_email_internal's read, the
    // address reads as free, and a second record is written at the same email -- which the next boot
    // sees as two records disputing one address and refuses permanently. The write-time
    // "Existing account file could not be read safely." guard does not cover it: that inspects the
    // DIRECTORY path, and a legacy flat record has nothing there.
    if (account_index_is_authoritative_for(root_directory)) {
        std::string occupied_path;
        // is_contested_email as well as the lookup: find_path_by_email refuses a DISPUTED address
        // exactly the way it refuses an absent one, so the lookup alone reads two records fighting
        // over an address as nobody holding it. find_account_by_email_internal below refuses for
        // the same reason and its caller only asks whether one was FOUND, so without this a third
        // record gets written at an address that already has two.
        if (account_index::find_path_by_email(email, &occupied_path, nullptr)
            || account_index::is_contested_email(email)) {
            set_error(error_message, "An account already exists for that email address.");
            return false;
        }
    }

    // NOT gated on the index being authoritative. Boot switches the index off for LOOKUPS the moment
    // a bucket cannot be read -- which is precisely when these reservations matter most, because the
    // scan that replaces it cannot see into that bucket either. What boot could not read stays
    // recorded regardless of whether the index is answering queries.
    if (account_index::is_quarantined(email) || email_bucket_is_quarantined(root_directory, email)) {
        set_error(error_message, "That email address cannot be used right now.");
        return false;
    }

    // THE quadratic. account_storage_contains_unreadable_records opens and JSON-parses EVERY
    // account record on the box, and this is an unauthenticated path -- anyone who can reach the
    // login prompt can make the single-threaded pulse loop do it, once per attempt, stalling every
    // player in the game. N creations cost N full parse-walks.
    //
    // With the index authoritative the walk answers a question the index has already answered.
    // After the boot sweep every record on disk has been VISITED: readable ones are indexed and
    // unreadable ones are quarantined (which is what this wave's shared-classifier change
    // guarantees -- an unreadable candidate is visited, not skipped), and boot refuses to run at
    // all past MAX_QUARANTINED_RECORDS_AT_BOOT. So the guard's real question, "is there a record we
    // cannot read that the index does not already know about", is answered "no" by construction,
    // and its escape hatch would have skipped every record it found anyway.
    //
    // What the guard was actually protecting -- creating a fresh account straight over a real
    // player's unparseable record -- is protected per address, twice over and without a walk: the
    // is_quarantined() refusal directly above reserves the address of every record boot could not
    // read, and write_account_file refuses with "Existing account file could not be read safely."
    // if anything unreadable is sitting at the destination path. That second one also covers the
    // residual case the index cannot see, a record that becomes unreadable AFTER boot.
    //
    // When the index is not authoritative for this root (the test binary, or a caller working
    // against another tree) the full scan still runs, unchanged.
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

    // The record just read, so it is no longer unreadable-since-boot. Cleared here rather than left
    // to the write chokepoint that set it: a plain login writes NOTHING (interpre.cpp only calls
    // clear_account_login_failures when there is a failure notice to show, and that function
    // early-returns when the counters are already zero), so a record repaired by hand went on being
    // listed by `account index` until something happened to write it or the server rebooted.
    if (account_index_is_authoritative_for(root_directory))
        account_index::clear_unreadable_at_runtime(normalize_email(stored_account.normalized_email));

    // The two checks that need no password, one each side of it: a blocked account is refused
    // before its password is hashed, and an unverified one is handed back, for the verification
    // prompt, only to the holder of its password. The harness entry (harness::TokenEntryPolicy)
    // runs the same two, so a refusal added here belongs there too.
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

std::string sanitize_failed_login_host(const std::string& host)
{
    std::string sanitized;
    sanitized.reserve(host.size());
    for (const char raw_character : host) {
        const unsigned char character = static_cast<unsigned char>(raw_character);
        // Reverse DNS supplies this string (comm.cpp: populate_descriptor_host), so it is
        // attacker-controlled and ends up both in the account file and on a player's screen.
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
        // Inside the cooldown the previous code is still pending and still works, so a player who
        // reconnected mid-flow can finish with the code already in their inbox.
        //
        // *code_expires_at deliberately keeps the synthetic value set above rather than the real
        // pending expiry: the caller stamps a visible connection deadline from it, and reporting
        // the stored expiry here made the moment the connection closed depend on when the earlier
        // code was issued -- an attacker-chosen, deterministic account-existence oracle. The real
        // code can therefore lapse a little before the connection does, which the code prompt
        // already handles.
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

// Shared by verify_password_reset_code and complete_password_reset so the two can never disagree
// about what counts as a failure. Loads the account, checks the code, and charges an attempt on
// mismatch (clearing the code at the cap). Writes only on mismatch -- a correct code leaves the
// stored record untouched.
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
            // The code dies, but password_reset_code_sent_at survives on purpose: it is the only
            // thing start_password_reset's resend cooldown reads. Clearing it here turned the cap
            // into an email-bombing tool -- burn five guesses, reconnect, and a fresh code was
            // mailed to the victim immediately, forever.
            stored_account->password_reset_code_hash.clear();
            stored_account->password_reset_code_expires_at = 0;
        }

        // If this write fails, the incremented attempt count (and, at the cap, the cleared code)
        // never reaches disk -- there is no way to enforce a persistent attempt cap from this layer
        // when persistence itself is broken. The result is captured (rather than discarded) so that
        // is visibly a considered decision, not an oversight: the user-facing outcome is unchanged
        // either way, since the caller already disconnects on this error, which remains the actual
        // enforcement.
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

    // Index fast path. The scan below (find_character_owner_account) is what runs when the index is
    // not authoritative for this root: the test binary, or a caller whose root_directory is not the
    // tree the index was built against (its stored paths would belong to the wrong tree).
    //
    // The return convention here is the whole risk of this function and is taken verbatim from the
    // scan: "resolved, and this character is linked to no account" is SUCCESS -- true, an empty
    // owner name and an empty error -- while false means a genuine failure to resolve. The
    // not-linked case is the common one (every save of an unlinked character), and account_cache
    // memoizes it, so returning false for it would make ordinary saves look like errors.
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
            // The index reports the two outcomes apart by whether it set a message: empty means
            // "no account owns this character" (the scan walks the whole tree, matches nothing and
            // returns true with an empty owner); non-empty means the owning record exists but is
            // quarantined, which the scan surfaces as a hard failure when the file will not parse.
            if (!index_error.empty()) {
                set_error(error_message, index_error);
                return false;
            }

            set_error(error_message, "");
            return true;
        }

        // The index answers with the owner's account name directly. This used to read and JSON-parse
        // the whole account record just to pull `account_name` back out of it -- on every save of
        // every linked character, which is the hottest caller this function has -- and the value was
        // already in hand: deserialize_account_from_json normalizes account_name with the same
        // normalize_account_name() upsert applied (account_management_storage.cpp:151), so the read
        // could only ever return the string the index already held.
        //
        // The trade being made: that read also proved the record still existed and still parsed, and
        // dropping it means trusting the index instead. That IS this design's premise -- the index is
        // authoritative while enabled, maintained at the single write chokepoint, and nothing in the
        // codebase deletes an account record (character deletion rewrites the record, it does not
        // remove one; see the no-erase-API note in account_index.h). A record that would not parse is
        // quarantined at boot and refused above rather than resolved. The scan below still reads
        // for the roots the index does not speak for.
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
        // The character file is the character. An object or exploits file may legitimately not
        // exist yet; the character file not existing is the one condition that means this rename
        // cannot be carried out at all, so it must not be forgiven along with them.
        bool required = false;
        bool moved = false;
    };

    // Both ends of every move come from the SAME derivation of the account's directory: the record
    // already in hand, via resolved_*_path -> account_record_directory, which reads
    // stored_account.normalized_email directly. Composing the destinations from the account NAME
    // instead would round-trip through resolve_account_storage_key, and one function holding two
    // independent derivations of one directory is the bug this branch has already had to fix twice
    // over in the quarantine key. For the new name there is no character link yet, so the object
    // and exploits forms fall through to their default file names -- which is what is wanted.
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

    // Refuse before moving anything if a destination is already occupied. account_has_character
    // above catches the ordinary case; this catches a stray file left by an interrupted rename,
    // which would otherwise be silently overwritten by std::rename.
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
            // A character can legitimately lack an object or exploits file, so those are skipped.
            // The character file is NOT skippable: validate_account_owned_character_path vouches
            // only for the SHAPE of the stored path (it string-compares against
            // character_json_file_name and stats nothing), so nothing before this point has
            // established that the file is there. Forgiving it moved nothing while account.json,
            // the index and player_table[].ch_file were all repointed at a name with no file --
            // the "[ ?? ???]" roster row this whole function exists to prevent, reported to the
            // immortal as a success.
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

    // The write is last, so a failure here leaves the account describing the state the files were
    // just restored to rather than a state that never existed on disk -- but only while nothing has
    // been committed. Once account.json is at its final path it names the moved files, and undoing
    // the moves then produces the "[ ?? ???]" roster row this function exists to prevent, reported
    // to the immortal as an error. What can still fail after the commit is retiring a stale copy,
    // which leaves litter, not a broken character.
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
    if (!validate_identifier_for_path(account_name, "Account name", error_message))
        return false;
    if (!is_valid_character_name(character_name, error_message))
        return false;

    AccountData stored_account;
    if (!read_account_file(root_directory, account_name, &stored_account, error_message))
        return false;

    const bool already_linked = account_has_character(stored_account, character_name);

    if (!already_linked) {
        std::string owner_account_name;
        if (!find_character_owner_account(root_directory, character_name, &owner_account_name, error_message))
            return false;
        if (!owner_account_name.empty() && normalize_account_name(owner_account_name) != normalize_account_name(account_name)) {
            set_error(error_message, "Character is already linked to account '" + owner_account_name + "'.");
            return false;
        }
    }

    CharacterMigrationData migrated_character;
    if (!migrate_legacy_character_by_name(root_directory, account_name, character_name, updated_at, &migrated_character, error_message))
        return false;

    if (!already_linked) {
        if (!add_character_to_account(&stored_account, character_name, error_message))
            return false;

        stored_account.updated_at = updated_at;
        if (!write_account_file(root_directory, stored_account, error_message))
            return false;
    }

    if (account)
        *account = stored_account;
    if (migration)
        *migration = migrated_character;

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

    // Restoring the staged files is right only while nothing has been committed. Once account.json
    // is at its final path it no longer lists the character, so putting its files back produces a
    // record and a set of files that disagree -- and db.cpp, reading the false as "nothing
    // happened", removes the players/ZZZ archive it made for exactly this recovery.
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

    // Past the commit the character is deleted whatever happens here: a staged copy that will not
    // unlink is litter beside the account, and reporting it as a failed deletion costs the archive.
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

