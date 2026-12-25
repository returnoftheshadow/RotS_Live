#include "rots/storage_keys/identity.h"

#include "rots/text_formatting/ascii.h"

#include <cstddef>

namespace rots::storage_keys {
namespace {
    // Maximum byte length of a normalized account or character key.
    constexpr std::size_t MAX_NAME_LENGTH = 20;
    // Maximum byte length of a normalized email address.
    constexpr std::size_t MAX_EMAIL_LENGTH = 100;
    // Allowed in a normalized account or character key.
    constexpr std::string_view NAME_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789_-";
    // Allowed before the '@' of a normalized email.
    constexpr std::string_view EMAIL_LOCAL_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789._%+-";
    // Allowed after the '@' of a normalized email.
    constexpr std::string_view EMAIL_DOMAIN_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789.-";
} // namespace

std::string normalize(std::string_view input)
{
    const std::string_view trimmed = ascii::trim(input);
    return ascii::to_lower_copy(trimmed);
}

bool valid_name(std::string_view name)
{
    if (name.empty() || name.size() > MAX_NAME_LENGTH) {
        return false;
    }

    const std::size_t invalid_pos = name.find_first_not_of(NAME_CHARACTERS);
    return invalid_pos == std::string_view::npos;
}

bool valid_character_name(std::string_view name)
{
    // Whitespace is never a name character, so an untrimmed name with any is refused.
    const std::string key = ascii::to_lower_copy(name);
    return valid_name(key);
}

bool valid_email(std::string_view email)
{
    const std::size_t separator = email.find('@');
    if (email.size() > MAX_EMAIL_LENGTH || separator == std::string_view::npos || separator == 0
        || separator + 1 == email.size()) {
        return false;
    }

    if (email.find("..") != std::string_view::npos) {
        return false;
    }

    const std::string_view local = email.substr(0, separator);
    const std::string_view domain = email.substr(separator + 1);
    if (local.front() == '.' || local.back() == '.' || domain.front() == '.' || domain.back() == '.') {
        return false;
    }

    if (domain.find('.') == std::string_view::npos) {
        return false;
    }

    const std::size_t invalid_local = local.find_first_not_of(EMAIL_LOCAL_CHARACTERS);
    if (invalid_local != std::string_view::npos) {
        return false;
    }

    const std::size_t invalid_domain = domain.find_first_not_of(EMAIL_DOMAIN_CHARACTERS);
    return invalid_domain == std::string_view::npos;
}

} // namespace rots::storage_keys
