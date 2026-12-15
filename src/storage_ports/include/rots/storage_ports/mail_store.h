#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <variant>

namespace rots::storage_ports {

// Own the persisted mail for one recipient.
class MailStore {
public:
    // Legacy block mail uses the normalized delivery name until the identity is resolved.
    // Name views are borrowed only during the call. Never collapse unmapped recipients into ID zero.
    using Recipient = std::variant<domain_ids::PersistentId, std::string_view>;
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::MailMessage>;
    virtual ~MailStore() = default;
    // Read the mail for one recipient, oldest first.
    [[nodiscard]] virtual StoreResult<Records> load_mailbox(Recipient recipient) const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_mailbox(TransactionGuard& batch, Recipient recipient, const Records& records) = 0;
};

} // namespace rots::storage_ports
