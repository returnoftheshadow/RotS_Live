#ifndef ROTS_ACCOUNT_DOMAIN_EMAIL_DELIVERY_H
#define ROTS_ACCOUNT_DOMAIN_EMAIL_DELIVERY_H

#include <string_view>

namespace rots::account_domain {

// Hands mail to the host's mail system.
class EmailDelivery {
public:
    virtual ~EmailDelivery() = default;
    // Returns whether the mail system accepted the message for recipient.
    [[nodiscard]] virtual bool send(
        std::string_view recipient, std::string_view subject, std::string_view body) = 0;
};

} // namespace rots::account_domain

#endif
