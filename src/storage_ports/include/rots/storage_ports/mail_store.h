#ifndef ROTS_STORAGE_PORTS_MAIL_STORE_H
#define ROTS_STORAGE_PORTS_MAIL_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <variant>

namespace rots::storage_ports {

// Reads and replaces saved mailboxes, one per recipient.
class MailStore {
public:
    // Who the mail is for: a character ID, or the normalized delivery name when legacy mail has no
    // known ID. Never pass ID zero for an unknown recipient. The name is borrowed only during the
    // call.
    using Recipient = std::variant<domain_ids::PersistentId, std::string_view>;
    // Load and save the whole mailbox oldest first, keeping input order for equal send times.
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
