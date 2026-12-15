#pragma once

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"

namespace rots::storage_ports {

// Own the persisted posts in display order.
class BoardStore {
public:
    // One complete versioned collection.
    using Records = persistence_dto::OperationalRecords<persistence_dto::BoardPost>;
    virtual ~BoardStore() = default;
    // Read the posts in display order.
    [[nodiscard]] virtual StoreResult<Records> load_board(std::int32_t board) const = 0;
    // Stage the replacement collection in source order.
    [[nodiscard]] virtual StoreStatus save_board(TransactionGuard& batch, std::int32_t board, const Records& records) = 0;
};

} // namespace rots::storage_ports
