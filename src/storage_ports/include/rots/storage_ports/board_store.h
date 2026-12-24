#ifndef ROTS_STORAGE_PORTS_BOARD_STORE_H
#define ROTS_STORAGE_PORTS_BOARD_STORE_H

#include "rots/persistence_dto/operational_records.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <cstdint>

namespace rots::storage_ports {

// Reads and replaces saved bulletin boards, one per board number.
class BoardStore {
public:
    // Stored representation of one bulletin board, including its post-number counter.
    using Records = persistence_dto::BoardRecord;
    virtual ~BoardStore() = default;
    // Returns the whole board for the given board number, with posts in display order.
    [[nodiscard]] virtual StoreResult<Records> load_board(std::int32_t board) const = 0;
    // Stages records as the whole board, retaining the post-number counter even when empty.
    [[nodiscard]] virtual StoreStatus save_board(
        TransactionGuard& batch, std::int32_t board, const Records& records) = 0;
};

} // namespace rots::storage_ports

#endif
