#include "rots/account_domain/identity_rules.h"
#include "rots/storage_keys/identity.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <iterator>

namespace rots::account_domain {
namespace {
    // The account name used when an address yields fewer than MIN_ACCOUNT_NAME_LENGTH characters.
    constexpr std::string_view FALLBACK_ACCOUNT_NAME = "acct";

    bool is_letter_or_digit(char character)
    {
        return ascii::is_alpha(character) || ascii::is_digit(character);
    }

    bool is_name_character(char character)
    {
        return is_letter_or_digit(character) || character == '_' || character == '-';
    }

    bool is_email_domain_character(char character)
    {
        return is_letter_or_digit(character) || character == '.' || character == '-';
    }

    bool is_email_local_character(char character)
    {
        return is_email_domain_character(character) || character == '_' || character == '%'
            || character == '+';
    }

    bool is_whitespace_or_control(char character)
    {
        const auto byte = static_cast<unsigned char>(character);
        return byte <= 0x20 || byte == 0x7f;
    }

    bool starts_or_ends_with_dot(std::string_view section)
    {
        return section.front() == '.' || section.back() == '.';
    }

    bool repeats_dot(std::string_view section)
    {
        return section.find("..") != section.npos;
    }
} // namespace

std::string_view describe(IdentityError error)
{
    switch (error) {
    case IdentityError::ACCOUNT_NAME_TOO_SHORT:
        return "Account names must be at least 3 characters long.";
    case IdentityError::ACCOUNT_NAME_TOO_LONG:
        return "Account names must be 20 characters or fewer.";
    case IdentityError::ACCOUNT_NAME_UNSUPPORTED_CHARACTER:
        return "Account names may only contain letters, numbers, '-' and '_'.";
    case IdentityError::CHARACTER_NAME_EMPTY:
        return "Character names must not be empty.";
    case IdentityError::CHARACTER_NAME_TOO_LONG:
        return "Character names must be 20 characters or fewer.";
    case IdentityError::CHARACTER_NAME_UNSUPPORTED_CHARACTER:
        return "Character names may only contain letters, numbers, '-' and '_'.";
    case IdentityError::EMAIL_TOO_LONG:
        return "Email addresses must be 100 characters or fewer.";
    case IdentityError::EMAIL_INCOMPLETE:
        return "Email addresses must contain text before and after '@'.";
    case IdentityError::EMAIL_WHITESPACE_OR_CONTROL:
        return "Email addresses may not contain whitespace or control characters.";
    case IdentityError::EMAIL_SEVERAL_RECIPIENTS:
        return "Email addresses must contain exactly one recipient address.";
    case IdentityError::EMAIL_DOMAIN_WITHOUT_DOT:
        return "Email addresses must include a domain like 'example.com'.";
    case IdentityError::EMAIL_DOT_AT_EDGE:
        return "Email addresses may not start or end a section with '.'.";
    case IdentityError::EMAIL_REPEATED_DOT:
        return "Email addresses may not contain repeated '.'.";
    case IdentityError::EMAIL_UNSUPPORTED_CHARACTER:
        return "Email addresses contain unsupported characters.";
    case IdentityError::PASSWORD_TOO_SHORT:
        return "Passwords must be at least 8 characters long.";
    case IdentityError::PASSWORD_WITHOUT_UPPERCASE:
        return "Passwords must include at least one uppercase letter.";
    case IdentityError::PASSWORD_WITHOUT_LOWERCASE:
        return "Passwords must include at least one lowercase letter.";
    case IdentityError::PASSWORD_WITHOUT_NUMBER:
        return "Passwords must include at least one number.";
    }
    return { };
}

std::string normalize_identity(std::string_view text)
{
    return storage_keys::normalize(text);
}

std::optional<IdentityError> check_account_name(std::string_view account_name)
{
    const std::string key = normalize_identity(account_name);
    if (key.size() < MIN_ACCOUNT_NAME_LENGTH) {
        return IdentityError::ACCOUNT_NAME_TOO_SHORT;
    }

    if (key.size() > MAX_ACCOUNT_NAME_LENGTH) {
        return IdentityError::ACCOUNT_NAME_TOO_LONG;
    }

    if (!std::all_of(key.begin(), key.end(), is_name_character)) {
        return IdentityError::ACCOUNT_NAME_UNSUPPORTED_CHARACTER;
    }
    return std::nullopt;
}

std::optional<IdentityError> check_character_name(std::string_view character_name)
{
    const std::string key = normalize_identity(character_name);
    if (key.empty()) {
        return IdentityError::CHARACTER_NAME_EMPTY;
    }

    if (key.size() > MAX_ACCOUNT_NAME_LENGTH) {
        return IdentityError::CHARACTER_NAME_TOO_LONG;
    }

    if (!std::all_of(key.begin(), key.end(), is_name_character)) {
        return IdentityError::CHARACTER_NAME_UNSUPPORTED_CHARACTER;
    }
    return std::nullopt;
}

std::optional<IdentityError> check_email(std::string_view email)
{
    const std::string key = normalize_identity(email);
    if (key.size() > MAX_EMAIL_LENGTH) {
        return IdentityError::EMAIL_TOO_LONG;
    }

    const std::size_t separator = key.find('@');
    if (separator == key.npos || separator == 0 || separator + 1 == key.size()) {
        return IdentityError::EMAIL_INCOMPLETE;
    }

    if (std::any_of(key.begin(), key.end(), is_whitespace_or_control)) {
        return IdentityError::EMAIL_WHITESPACE_OR_CONTROL;
    }

    const std::string_view address = key;
    const std::string_view local = address.substr(0, separator);
    const std::string_view domain = address.substr(separator + 1);
    if (domain.find_first_of(",;") != domain.npos) {
        return IdentityError::EMAIL_SEVERAL_RECIPIENTS;
    }

    if (domain.find('.') == domain.npos) {
        return IdentityError::EMAIL_DOMAIN_WITHOUT_DOT;
    }

    const bool local_edge_dot = starts_or_ends_with_dot(local);
    const bool domain_edge_dot = starts_or_ends_with_dot(domain);
    if (local_edge_dot || domain_edge_dot) {
        return IdentityError::EMAIL_DOT_AT_EDGE;
    }

    const bool local_repeated_dot = repeats_dot(local);
    const bool domain_repeated_dot = repeats_dot(domain);
    if (local_repeated_dot || domain_repeated_dot) {
        return IdentityError::EMAIL_REPEATED_DOT;
    }

    const bool local_valid = std::all_of(local.begin(), local.end(), is_email_local_character);
    const bool domain_valid = std::all_of(domain.begin(), domain.end(), is_email_domain_character);
    if (!local_valid || !domain_valid) {
        return IdentityError::EMAIL_UNSUPPORTED_CHARACTER;
    }
    return std::nullopt;
}

std::optional<IdentityError> check_password(std::string_view password)
{
    if (password.size() < MIN_PASSWORD_LENGTH) {
        return IdentityError::PASSWORD_TOO_SHORT;
    }

    bool has_uppercase = false;
    bool has_lowercase = false;
    bool has_number = false;
    for (const char character : password) {
        has_uppercase = has_uppercase || (character >= 'A' && character <= 'Z');
        has_lowercase = has_lowercase || (character >= 'a' && character <= 'z');
        has_number = has_number || ascii::is_digit(character);
    }

    if (!has_uppercase) {
        return IdentityError::PASSWORD_WITHOUT_UPPERCASE;
    }

    if (!has_lowercase) {
        return IdentityError::PASSWORD_WITHOUT_LOWERCASE;
    }

    if (!has_number) {
        return IdentityError::PASSWORD_WITHOUT_NUMBER;
    }
    return std::nullopt;
}

std::string account_name_candidate(std::string_view normalized_email, int sequence)
{
    const std::size_t separator = normalized_email.find('@');
    const std::string_view local = normalized_email.substr(0, separator);
    std::string name;
    std::copy_if(local.begin(), local.end(), std::back_inserter(name), is_name_character);
    if (name.size() < MIN_ACCOUNT_NAME_LENGTH) {
        name = FALLBACK_ACCOUNT_NAME;
    }

    std::string suffix;
    if (sequence > 0) {
        suffix = std::to_string(sequence);
    }

    const std::size_t prefix_limit = MAX_ACCOUNT_NAME_LENGTH - suffix.size();
    return name.substr(0, prefix_limit) + suffix;
}

// A remote party chooses its host name, so control characters must not reach files or screens.
std::string printable_login_host(std::string_view host)
{
    std::string printable;
    for (const char character : host) {
        if (character < 0x20 || character > 0x7e) {
            continue;
        }

        printable.push_back(character);
        if (printable.size() == MAX_LOGIN_HOST_LENGTH) {
            break;
        }
    }
    return printable;
}

} // namespace rots::account_domain
