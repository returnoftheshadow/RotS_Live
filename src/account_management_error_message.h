#ifndef ACCOUNT_MANAGEMENT_ERROR_MESSAGE_H
#define ACCOUNT_MANAGEMENT_ERROR_MESSAGE_H

#include <string>

namespace account {

// Stores message in *error_message, or does nothing when error_message is null. Most account
// functions store "" when they succeed.
inline void set_error(std::string* error_message, const std::string& message)
{
    if (error_message)
        *error_message = message;
}

} // namespace account

#endif
