#ifndef ROTS_ACCOUNT_DOMAIN_ACCOUNT_EMAILS_H
#define ROTS_ACCOUNT_DOMAIN_ACCOUNT_EMAILS_H

#include <string>
#include <string_view>

// The wording of the mails an account receives.
namespace rots::account_domain {

// One mail, without its recipient.
struct AccountEmail {
    std::string subject; // The subject line.
    std::string body; // Lines end with '\n'; the last line has no ending.
};

// Returns the mail that carries a verification code to address.
[[nodiscard]] AccountEmail verification_email(std::string_view address, std::string_view code);

// Returns the mail that carries a password-reset code to address.
[[nodiscard]] AccountEmail password_reset_email(std::string_view address, std::string_view code);

} // namespace rots::account_domain

#endif
