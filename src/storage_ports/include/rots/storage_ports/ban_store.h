#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Own the persisted site restrictions.
class BanStore {
public:
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::BanRecord>;
    virtual ~BanStore() = default;
    // Read the site restrictions.
    [[nodiscard]] virtual StoreResult<Records> load_bans() const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_bans(TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports
