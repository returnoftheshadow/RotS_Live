#ifndef ROTS_ACCOUNT_DOMAIN_EMAIL_REDACTION_H
#define ROTS_ACCOUNT_DOMAIN_EMAIL_REDACTION_H

#include <string>
#include <string_view>

// Redaction of account email addresses embedded in operator-facing error messages.
namespace rots::account_domain {

// Obfuscates every email-shaped token inside text while preserving surrounding paths and messages.
[[nodiscard]] std::string obfuscate_emails_in_text(std::string_view text);

} // namespace rots::account_domain

#endif
