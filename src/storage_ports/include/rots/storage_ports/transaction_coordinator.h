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

    // Returns the current character-index revision; a repository snapshot is usable for changes
    // only while its revision matches.
    [[nodiscard]] std::uint64_t character_revision() const { return revision; }

    // Succeeds when a snapshot taken at indexed_revision is usable for changes; returns
    // RECOVERY_REQUIRED if a commit stopped halfway since, or INDEX_STALE otherwise.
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

    // Advances the character-index revision to expire earlier snapshots.
    void invalidate_character_indexes() { ++revision; }

    // Commits a batch that adds, removes, or moves a listed character or changes its ID or level;
    // expires all existing snapshots once published, even in part.
    [[nodiscard]] StoreStatus commit_character_change(TransactionGuard& batch)
    {
        const StoreStatus result = commit_unindexed_change(batch);
        if (published(result)) {
            invalidate_character_indexes();
        }

        return result;
    }

    // Commits a batch that writes account or character records without changing any listed name,
    // owner, ID, or level; expires snapshots only if the commit stops halfway.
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
