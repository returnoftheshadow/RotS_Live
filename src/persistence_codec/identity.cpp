#include "rots/persistence_codec/identity.h"
namespace rots::persistence_codec {
namespace {
    constexpr std::string_view ALPHANUMERIC = "abcdefghijklmnopqrstuvwxyz0123456789";
}
std::string normalize(std::string_view input)
{
    constexpr std::string_view spaces = " \t\v\r\n\f";
    const auto first = input.find_first_not_of(spaces);
    if (first == input.npos) {
        return { };
    }
    std::string result(input.substr(first, input.find_last_not_of(spaces) - first + 1));
    for (char& letter : result) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }
    return result;
}

bool valid_name(std::string_view name)
{
    return !name.empty() && name.size() <= 20 && name.find_first_not_of(std::string(ALPHANUMERIC) + "_-") == name.npos;
}

bool valid_character_name(std::string_view name)
{
    return name.find_first_of(" \t\v\r\n\f") == name.npos && valid_name(normalize(name));
}

bool valid_email(std::string_view email)
{
    const auto separator = email.find('@');
    if (email.size() > 100 || separator == email.npos || !separator || separator + 1 == email.size() || email.find("..") != email.npos) {
        return false;
    }
    const auto local = email.substr(0, separator);
    const auto domain = email.substr(separator + 1);
    return local.front() != '.' && local.back() != '.' && domain.front() != '.' && domain.back() != '.'
        && domain.find('.') != domain.npos && local.find_first_not_of(std::string(ALPHANUMERIC) + "._%+-") == local.npos
        && domain.find_first_not_of(std::string(ALPHANUMERIC) + ".-") == domain.npos;
}
} // namespace rots::persistence_codec
