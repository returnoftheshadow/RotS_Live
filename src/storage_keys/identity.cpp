#include "rots/storage_keys/identity.h"

#include "rots/text_formatting/ascii.h"

namespace rots::storage_keys {
namespace {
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
    return !name.empty() && name.size() <= 20
        && name.find_first_not_of(NAME_CHARACTERS) == name.npos;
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
    if (email.size() > 100 || separator == email.npos || !separator
        || separator + 1 == email.size() || email.find("..") != email.npos) {
        return false;
    }

    const std::string_view local = email.substr(0, separator);
    const std::string_view domain = email.substr(separator + 1);
    return local.front() != '.' && local.back() != '.' && domain.front() != '.'
        && domain.back() != '.' && domain.find('.') != domain.npos
        && local.find_first_not_of(EMAIL_LOCAL_CHARACTERS) == local.npos
        && domain.find_first_not_of(EMAIL_DOMAIN_CHARACTERS) == domain.npos;
}

} // namespace rots::storage_keys
