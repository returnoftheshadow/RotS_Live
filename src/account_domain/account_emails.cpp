#include "rots/account_domain/account_emails.h"
#include "rots/account_domain/mailed_code.h"

namespace rots::account_domain {
namespace {
    // Formats the sentence stating how many minutes a mailed code remains valid.
    std::string lifetime_line()
    {
        const std::string minutes = std::to_string(CODE_LIFETIME_SECONDS / 60);
        return "This code is valid for " + minutes + " minutes.\n\n";
    }
} // namespace

AccountEmail verification_email(std::string_view address, std::string_view code)
{
    const std::string validity = lifetime_line();
    AccountEmail email;
    email.subject = "RotS account verification code";
    email.body = "A verification code was requested for your RotS account.\n\n";
    email.body.append("Email: ");
    email.body.append(address);
    email.body.append("\nVerification code: ");
    email.body.append(code);
    email.body.append("\n");
    email.body.append(validity);
    email.body.append("If you did not request this code, you can ignore this email.");
    return email;
}

AccountEmail password_reset_email(std::string_view address, std::string_view code)
{
    const std::string validity = lifetime_line();
    AccountEmail email;
    email.subject = "RotS account password reset code";
    email.body = "A password reset was requested for your RotS account.\n\n";
    email.body.append("Email: ");
    email.body.append(address);
    email.body.append("\nPassword reset code: ");
    email.body.append(code);
    email.body.append("\n");
    email.body.append(validity);
    email.body.append(
        "If you did not request this reset, you can ignore this email. Your password has\n"
        "not been changed.");
    return email;
}

} // namespace rots::account_domain
