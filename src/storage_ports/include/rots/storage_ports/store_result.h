#pragma once

#include "rots/outcome/outcome.h"
#include <variant>

namespace rots::storage_ports {

// Why a store operation failed, in terms of what the caller does next. A load by a valid key
// returns NotFound when nothing is saved under that key.
enum class StoreError {
    NotFound, // No record exists.
    AlreadyExists, // Creation would overwrite a record.
    Conflict, // Competing change or duplicate target.
    CorruptData, // Existing record could not be decoded.
    InvalidArgument, // The store cannot accept this key, value or batch.
    IoFailure, // Operation failed before publication or rolled back.
    TransactionClosed, // The batch has already finished.
    Aborted, // abort() or a failed staging call invalidated this batch.
    CleanupFailed, // No changes remain published, but scratch data remains.
    RecoveryRequired, // Rollback was incomplete. Preserve recovery files.
    CommittedCleanupFailed // All changes published. Do not repeat the operation.
};

// The value a store operation produced, or why it failed.
template <class Value>
using StoreResult = outcome::Outcome<Value, StoreError>;
// The result of a store operation that produces no value.
using StoreStatus = StoreResult<std::monostate>;

// True when the entire commit is visible, even if cleanup still needs attention.
// RecoveryRequired can indicate partial visibility and requires inspection before retry.
[[nodiscard]] inline bool published(const StoreStatus& commit_result)
{
    return commit_result || *commit_result.error() == StoreError::CommittedCleanupFailed;
}

} // namespace rots::storage_ports
