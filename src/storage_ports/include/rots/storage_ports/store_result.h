#ifndef ROTS_STORAGE_PORTS_STORE_RESULT_H
#define ROTS_STORAGE_PORTS_STORE_RESULT_H

#include "rots/outcome/outcome.h"
#include <variant>

namespace rots::storage_ports {

// Why a store operation failed, in terms of what the caller does next. A load by a valid key
// returns NOT_FOUND when nothing is saved under that key.
enum class StoreError {
    NOT_FOUND, // No record exists.
    ALREADY_EXISTS, // Creation would overwrite a record.
    CONFLICT, // Competing change or duplicate target.
    CORRUPT_DATA, // Existing record could not be decoded.
    INVALID_ARGUMENT, // The store cannot accept this key, value or batch.
    IO_FAILURE, // Operation failed before publication or rolled back.
    TRANSACTION_CLOSED, // The batch has already finished.
    ABORTED, // abort() or a failed staging call invalidated this batch.
    CLEANUP_FAILED, // No changes remain published, but scratch data remains.
    RECOVERY_REQUIRED, // Rollback was incomplete. Preserve recovery files.
    INDEX_STALE, // The caller's character index is missing or out of date. Rebuild it and retry.
    COMMITTED_CLEANUP_FAILED // All changes published. Do not repeat the operation.
};

// The value a store operation produced, or why it failed.
template <class Value>
using StoreResult = outcome::Outcome<Value, StoreError>;
// The result of a store operation that produces no value.
using StoreStatus = StoreResult<std::monostate>;

// Returns true when the entire commit is visible, even if cleanup still needs attention.
// RECOVERY_REQUIRED can indicate partial visibility and requires inspection before retry.
[[nodiscard]] inline bool published(const StoreStatus& commit_result)
{
    if (commit_result) {
        return true;
    }

    return *commit_result.error() == StoreError::COMMITTED_CLEANUP_FAILED;
}

} // namespace rots::storage_ports

#endif
