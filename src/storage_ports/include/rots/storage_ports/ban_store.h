#ifndef ROTS_STORAGE_PORTS_BAN_STORE_H
#define ROTS_STORAGE_PORTS_BAN_STORE_H

#include "rots/persistence_dto/ban_record.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Reads and replaces the saved list of site bans.
class BanStore {
public:
    // Every recorded site ban.
    using Records = persistence_dto::OperationalRecords<persistence_dto::BanRecord>;
    virtual ~BanStore() = default;
    // Returns every ban, oldest first, retaining stored order for equal creation times.
    [[nodiscard]] virtual StoreResult<Records> load_bans() const = 0;
    // Stages the complete list by creation time, preserving input order for ties.
    [[nodiscard]] virtual StoreStatus save_bans(
        TransactionGuard& batch, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
