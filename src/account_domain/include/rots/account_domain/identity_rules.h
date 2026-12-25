#ifndef ROTS_ACCOUNT_DOMAIN_IDENTITY_RULES_H
#define ROTS_ACCOUNT_DOMAIN_IDENTITY_RULES_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// Decides whether an account name, character name, email address or password is acceptable, and
// why not.
namespace rots::account_domain {

// Minimum normalized account name length in bytes.
inline constexpr std::size_t MIN_ACCOUNT_NAME_LENGTH = 3;
// Maximum normalized account name length in bytes (also the limit for existing character names).
inline constexpr std::size_t MAX_ACCOUNT_NAME_LENGTH = 20;
// Maximum normalized email length in bytes, keeping derived character file paths within storage
// limits.
inline constexpr std::size_t MAX_EMAIL_LENGTH = 100;
// Minimum password length in bytes.
inline constexpr std::size_t MIN_PASSWORD_LENGTH = 8;
// Maximum length in bytes kept by printable_login_host.
inline constexpr std::size_t MAX_LOGIN_HOST_LENGTH = 49;

// How many names account_name_candidate offers one address before registration gives up.
inline constexpr int ACCOUNT_NAME_CANDIDATES = 1000;

// The first rule a refused name, address or password breaks.
enum class IdentityError {
    ACCOUNT_NAME_TOO_SHORT,
    ACCOUNT_NAME_TOO_LONG,
    ACCOUNT_NAME_UNSUPPORTED_CHARACTER,
    CHARACTER_NAME_EMPTY,
    CHARACTER_NAME_TOO_LONG,
    CHARACTER_NAME_UNSUPPORTED_CHARACTER,
    EMAIL_TOO_LONG,
    EMAIL_INCOMPLETE, // No '@', or nothing on one side of it.
    EMAIL_WHITESPACE_OR_CONTROL,
    EMAIL_SEVERAL_RECIPIENTS,
    EMAIL_DOMAIN_WITHOUT_DOT,
    EMAIL_DOT_AT_EDGE,
    EMAIL_REPEATED_DOT,
    EMAIL_UNSUPPORTED_CHARACTER,
    PASSWORD_TOO_SHORT,
    PASSWORD_WITHOUT_UPPERCASE,
    PASSWORD_WITHOUT_LOWERCASE,
    PASSWORD_WITHOUT_NUMBER
};

// Returns the sentence that tells the player which rule was broken.
[[nodiscard]] std::string_view describe(IdentityError error);

// Returns text as names and addresses are stored and compared: without surrounding whitespace and
// in lower case.
[[nodiscard]] std::string normalize_identity(std::string_view text);

// Returns the first broken rule for account_name after normalization, or std::nullopt when valid.
[[nodiscard]] std::optional<IdentityError> check_account_name(std::string_view account_name);

// Returns the first broken rule for character_name after normalization, or std::nullopt when
// valid.
[[nodiscard]] std::optional<IdentityError> check_character_name(std::string_view character_name);

// Returns the first broken rule for email after normalization, or std::nullopt when valid.
[[nodiscard]] std::optional<IdentityError> check_email(std::string_view email);

// Returns the first broken rule for password as given without trimming, or std::nullopt when
// valid.
[[nodiscard]] std::optional<IdentityError> check_password(std::string_view password);

// Returns an account name made from the part of normalized_email before '@', or from "acct" when
// too little of it is usable. A positive sequence is appended within the length limit.
[[nodiscard]] std::string account_name_candidate(std::string_view normalized_email, int sequence);

// Returns the printable ASCII characters of host, cut to MAX_LOGIN_HOST_LENGTH.
[[nodiscard]] std::string printable_login_host(std::string_view host);

} // namespace rots::account_domain

#endif
