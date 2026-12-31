#include "rots/account_domain/email_redaction.h"

#include "rots/text_formatting/ascii.h"

#include <cstddef>

namespace rots::account_domain {

namespace {

    constexpr std::size_t SHORT_PREFIX_LENGTH = 1;
    constexpr std::size_t LONG_PREFIX_LENGTH = 2;
    constexpr std::size_t LONG_LABEL_MIN_LENGTH = 3;

    // Keeps up to 2 leading characters of the local part and domain label plus the TLD when present
    // (e.g., "player@example.com" -> "pl***@ex***.com") for operator diagnosis without raw PII.
    std::string obfuscate_email_token(std::string_view token)
    {
        const std::size_t at_index = token.find('@');
        if (at_index == std::string_view::npos) {
            return std::string(token);
        }

        const bool has_multiple_ats = token.find('@', at_index + 1) != std::string_view::npos;
        if (at_index == 0 || at_index + 1 >= token.size() || has_multiple_ats) {
            return "***@***";
        }

        const std::string_view local = token.substr(0, at_index);
        const std::string_view domain = token.substr(at_index + 1);
        std::size_t local_keep = SHORT_PREFIX_LENGTH;
        if (local.size() >= LONG_LABEL_MIN_LENGTH) {
            local_keep = LONG_PREFIX_LENGTH;
        }

        const std::string_view local_prefix = local.substr(0, local_keep);
        std::string result(local_prefix);
        result += "***@";

        const std::size_t last_dot = domain.rfind('.');
        if (last_dot == std::string_view::npos || last_dot == 0 || last_dot + 1 >= domain.size()) {
            result += domain.substr(0, SHORT_PREFIX_LENGTH);
            result += "***";
            return result;
        }

        const std::string_view host = domain.substr(0, last_dot);
        const std::string_view tld = domain.substr(last_dot);
        std::size_t host_keep = SHORT_PREFIX_LENGTH;
        if (host.size() >= LONG_LABEL_MIN_LENGTH) {
            host_keep = LONG_PREFIX_LENGTH;
        }

        result += host.substr(0, host_keep);
        result += "***";
        result += tld;
        return result;
    }

    // Returns true for characters that can appear inside an email token in text such as filesystem
    // paths and error messages.
    bool is_email_token_char(char character)
    {
        const bool is_alpha = ascii::is_alpha(character);
        const bool is_digit = ascii::is_digit(character);
        if (is_alpha || is_digit) {
            return true;
        }

        return character == '.' || character == '_' || character == '-' || character == '+'
            || character == '%' || character == '@';
    }

} // namespace

std::string obfuscate_emails_in_text(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        if (!is_email_token_char(text[index])) {
            result.push_back(text[index]);
            ++index;
            continue;
        }

        const std::size_t token_start = index;
        while (index < text.size() && is_email_token_char(text[index])) {
            ++index;
        }

        const std::string_view token = text.substr(token_start, index - token_start);
        if (token.find('@') != std::string_view::npos) {
            result += obfuscate_email_token(token);
        } else {
            result += token;
        }
    }

    return result;
}

} // namespace rots::account_domain
