#ifndef ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H
#define ROTS_STORAGE_PORTS_TRANSACTION_COORDINATOR_H

#include "rots/storage_ports/store_result.h"
#include <cstdint>
#include <memory>
#include <optional>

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

    // Succeeds when a snapshot taken at indexed_revision, if any, can be used for changes.
    // RECOVERY_REQUIRED when a commit has stopped halfway since, so that the stored files need
    // inspection first. Otherwise INDEX_STALE, which a rebuild cures.
    [[nodiscard]] StoreStatus check_character_index(
        std::optional<std::uint64_t> indexed_revision) const
    {
        if (indexed_revision == revision) {
            return StoreStatus::success({ });
        }

        if (indexed_revision.value_or(0) < halted_revision) {
            return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
        }
        return StoreStatus::failure(StoreError::INDEX_STALE);
    }

    // Invalidate earlier snapshots after publication or when the stored state is uncertain.
    void invalidate_character_indexes() { ++revision; }

    // Commit a batch from this coordinator that adds, removes or moves a listed character, or
    // changes its ID or level. All existing snapshots expire once it is published, even in part.
    [[nodiscard]] StoreStatus commit_character_change(TransactionGuard& batch)
    {
        const StoreStatus result = commit_unindexed_change(batch);
        if (published(result)) {
            invalidate_character_indexes();
        }
        return result;
    }

    // Commit a batch from this coordinator that writes account or character records but leaves
    // every listed name, owner, ID and level alone. Snapshots expire only if it stops halfway.
    [[nodiscard]] StoreStatus commit_unindexed_change(TransactionGuard& batch)
    {
        const StoreStatus result = batch.commit();
        if (!result && *result.error() == StoreError::RECOVERY_REQUIRED) {
            invalidate_character_indexes();
            halted_revision = revision;
        }
        return result;
    }

    // Opens a batch. The coordinator must outlive the returned guard. Serialize readers with commit
    // when they need a consistent view of several records.
    [[nodiscard]] virtual StoreResult<std::unique_ptr<TransactionGuard>> begin_write() = 0;

private:
    std::uint64_t revision = 0; // Character index revision shared by this backend's adapters.
    std::uint64_t halted_revision = 0; // Revision of the last commit that stopped halfway, or 0.
};

} // namespace rots::storage_ports

#endif
