#ifndef ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H
#define ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H

#include "rots/storage_ports/store_result.h"
#include <cstdint>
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

    // All character writers for a backend share this coordinator and serialize their calls.
    // A repository snapshot is usable for changes only while its revision matches.
    [[nodiscard]] std::uint64_t character_revision() const { return revision; }

    // Invalidate earlier snapshots after publication or when the stored state is uncertain.
    void invalidate_character_indexes() { ++revision; }

    // Commit a batch from this coordinator that changes character records or rosters.
    // All existing snapshots expire on publication, including partial publication.
    [[nodiscard]] StoreStatus commit_character_change(TransactionGuard& batch)
    {
        const auto result = batch.commit();
        if (published(result) || *result.error() == StoreError::RECOVERY_REQUIRED) {
            invalidate_character_indexes();
        }
        return result;
    }

    // Opens a batch. The coordinator must outlive the returned guard. Serialize readers with commit
    // when they need a consistent view of several records.
    [[nodiscard]] virtual StoreResult<std::unique_ptr<TransactionGuard>> begin_write() = 0;

private:
    std::uint64_t revision = 0; // Character index revision shared by this backend's adapters.
};

} // namespace rots::storage_ports

#endif
