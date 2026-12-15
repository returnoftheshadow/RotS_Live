#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Own the persisted mail for one recipient.
class MailStore {
public:
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::MailMessage>;
    virtual ~MailStore() = default;
    // Read the mail for one recipient.
    [[nodiscard]] virtual StoreResult<Records> load_mailbox(domain_ids::PersistentId recipient) const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_mailbox(TransactionGuard& batch, domain_ids::PersistentId recipient, const Records& records) = 0;
};

} // namespace rots::storage_ports
