#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Own the persisted player kill history.
class PkillStore {
public:
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::PkillRecord>;
    virtual ~PkillStore() = default;
    // Read the player kill history.
    [[nodiscard]] virtual StoreResult<Records> load_kills() const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_kills(TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports
