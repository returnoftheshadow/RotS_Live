#ifndef ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H
#define ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H

#include "rots/storage_ports/store_result.h"
#include <memory>

namespace rots::storage_ports {

// A single write batch. Staged changes are published only by commit(); destroying an uncommitted
// guard discards them.
class TransactionGuard {
public:
    virtual ~TransactionGuard() = default;
    // Invalidates an uncommitted batch: commit() then publishes nothing and returns ABORTED.
    virtual void abort() noexcept = 0;
    // Publishes every staged change. A guard commits once; later calls return TRANSACTION_CLOSED.
    // Check published() before retrying a failure.
    [[nodiscard]] virtual StoreStatus commit() = 0;
};

// Opens write scopes shared by stores of the same backend instance.
class TransactionCoordinator {
public:
    virtual ~TransactionCoordinator() = default;
    // Opens a batch. The coordinator must outlive the returned guard. Serialize readers with commit
    // when they need a consistent view of several records.
    [[nodiscard]] virtual StoreResult<std::unique_ptr<TransactionGuard>> begin_write() = 0;
};

} // namespace rots::storage_ports

#endif
