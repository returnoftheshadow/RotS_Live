#include "rots/persistence_codec/identity.h"
namespace rots::persistence_codec {
namespace {
    // ASCII whitespace.
    constexpr std::string_view WHITESPACE = " \t\v\r\n\f";
    // Allowed in a normalized account or character key.
    constexpr std::string_view NAME_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789_-";
    // Allowed before the '@' of a normalized email.
    constexpr std::string_view EMAIL_LOCAL_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789._%+-";
    // Allowed after the '@' of a normalized email.
    constexpr std::string_view EMAIL_DOMAIN_CHARACTERS = "abcdefghijklmnopqrstuvwxyz0123456789.-";
} // namespace

std::string normalize(std::string_view input)
{
    const auto first = input.find_first_not_of(WHITESPACE);
    if (first == input.npos) {
        return { };
    }

    const auto last = input.find_last_not_of(WHITESPACE);
    std::string result(input.substr(first, last - first + 1));
    for (char& letter : result) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }

    return result;
}

bool valid_name(std::string_view name)
{
    return !name.empty() && name.size() <= 20
        && name.find_first_not_of(NAME_CHARACTERS) == name.npos;
}

bool valid_character_name(std::string_view name)
{
    if (name.find_first_of(WHITESPACE) != name.npos) {
        return false;
    }

    const std::string key = normalize(name);
    return valid_name(key);
}

bool valid_email(std::string_view email)
{
    const auto separator = email.find('@');
    if (email.size() > 100 || separator == email.npos || !separator
        || separator + 1 == email.size() || email.find("..") != email.npos) {
        return false;
    }

    const auto local = email.substr(0, separator);
    const auto domain = email.substr(separator + 1);
    return local.front() != '.' && local.back() != '.' && domain.front() != '.'
        && domain.back() != '.' && domain.find('.') != domain.npos
        && local.find_first_not_of(EMAIL_LOCAL_CHARACTERS) == local.npos
        && domain.find_first_not_of(EMAIL_DOMAIN_CHARACTERS) == domain.npos;
}
} // namespace rots::persistence_codec
