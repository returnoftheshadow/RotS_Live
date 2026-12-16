#pragma once

#include "rots/storage_ports/store_result.h"
#include <memory>

namespace rots::storage_ports {

// A single write batch. Destroying an uncommitted guard discards its staged changes.
class TransactionGuard {
public:
    virtual ~TransactionGuard() = default;
    // Invalidate the entire batch when validation fails before staging.
    virtual void abort() noexcept = 0;
    // Consume this batch once. Check for recovery or cleanup errors before retrying.
    [[nodiscard]] virtual StoreStatus commit() = 0;
};

// Opens write scopes shared by stores of the same backend instance.
class TransactionCoordinator {
public:
    virtual ~TransactionCoordinator() = default;
    // Keep the coordinator alive until the guard is destroyed. Serialize readers with commit when a consistent multi-record view is needed.
    [[nodiscard]] virtual StoreResult<std::unique_ptr<TransactionGuard>> begin_write() = 0;
};

} // namespace rots::storage_ports
