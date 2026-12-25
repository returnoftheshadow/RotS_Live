#ifndef ROTS_STORAGE_PORTS_PKILL_STORE_H
#define ROTS_STORAGE_PORTS_PKILL_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/pkill_record.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Reads and replaces the saved player kill history.
class PkillStore {
public:
    // Stored kill entries, ordered oldest first with input order preserved for equal timestamps.
    // A kill can lack its killer, its victim or both (see PkillRecord); its point changes still count.
    using Records = persistence_dto::OperationalRecords<persistence_dto::PkillRecord>;
    virtual ~PkillStore() = default;
    // Returns the whole history.
    [[nodiscard]] virtual StoreResult<Records> load_kills() const = 0;
    // Stages records as the whole history.
    [[nodiscard]] virtual StoreStatus save_kills(
        TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
