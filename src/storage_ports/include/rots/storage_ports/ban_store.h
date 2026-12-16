#ifndef ROTS_STORAGE_PORTS_BAN_STORE_H
#define ROTS_STORAGE_PORTS_BAN_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Reads and replaces the saved list of site bans.
class BanStore {
public:
    // Every recorded site ban.
    using Records = persistence_dto::OperationalRecords<persistence_dto::BanRecord>;
    virtual ~BanStore() = default;
    // Returns the whole list, in saved order.
    [[nodiscard]] virtual StoreResult<Records> load_bans() const = 0;
    // Stages records as the whole list, keeping their order.
    [[nodiscard]] virtual StoreStatus save_bans(
        TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
