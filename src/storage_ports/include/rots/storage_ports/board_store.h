#ifndef ROTS_STORAGE_PORTS_BOARD_STORE_H
#define ROTS_STORAGE_PORTS_BOARD_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <cstdint>

namespace rots::storage_ports {

// Reads and replaces saved bulletin boards, one per board number.
class BoardStore {
public:
    // Load and save posts in display order, retaining the counter even on an empty board.
    using Records = persistence_dto::BoardRecord;
    virtual ~BoardStore() = default;
    // Returns the whole board with that number.
    [[nodiscard]] virtual StoreResult<Records> load_board(std::int32_t board) const = 0;
    // Stages records as the whole board.
    [[nodiscard]] virtual StoreStatus save_board(
        TransactionGuard& batch, std::int32_t board, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
