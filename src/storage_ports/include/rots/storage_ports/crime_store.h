#ifndef ROTS_STORAGE_PORTS_CRIME_STORE_H
#define ROTS_STORAGE_PORTS_CRIME_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Reads and replaces the saved list of offences.
class CrimeStore {
public:
    // Every recorded offence.
    using Records = persistence_dto::OperationalRecords<persistence_dto::CrimeRecord>;
    virtual ~CrimeStore() = default;
    // Returns the whole list, in saved order.
    [[nodiscard]] virtual StoreResult<Records> load_crimes() const = 0;
    // Stages records as the whole list, keeping their order.
    [[nodiscard]] virtual StoreStatus save_crimes(
        TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
