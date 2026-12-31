#ifndef ROTS_STORAGE_PORTS_MAIL_STORE_H
#define ROTS_STORAGE_PORTS_MAIL_STORE_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/mail_message.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <variant>

namespace rots::storage_ports {

// Reads and replaces saved mailboxes, one per recipient.
class MailStore {
public:
    // Nonzero persistent character ID, or a borrowed normalized delivery name for legacy mail
    // without a known ID. The name view is used only during the call.
    using Recipient = std::variant<domain_ids::PersistentId, std::string_view>;
    // Stored mailbox entries, ordered oldest first with input order preserved for equal send times.
    using Records = persistence_dto::OperationalRecords<persistence_dto::MailMessage>;
    virtual ~MailStore() = default;
    // Returns the recipient's whole mailbox.
    [[nodiscard]] virtual StoreResult<Records> load_mailbox(Recipient recipient) const = 0;
    // Stages records as the recipient's whole mailbox.
    [[nodiscard]] virtual StoreStatus save_mailbox(
        TransactionGuard& batch, Recipient recipient, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
