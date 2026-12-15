#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Own the persisted recorded offences.
class CrimeStore {
public:
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::CrimeRecord>;
    virtual ~CrimeStore() = default;
    // Read the recorded offences.
    [[nodiscard]] virtual StoreResult<Records> load_crimes() const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_crimes(TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports
