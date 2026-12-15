#pragma once

#include "rots/outcome/outcome.h"

namespace rots::storage_ports {

// Caller actions for failed store operations. Missing records are ordinary lookups.
enum class StoreError {
    NotFound, // No record exists.
    AlreadyExists, // Creation would overwrite a record.
    Conflict, // Competing change or duplicate target.
    CorruptData, // Existing record could not be decoded.
    InvalidArgument, // Unsupported key or location.
    IoFailure, // Operation failed before publication or rolled back.
    TransactionClosed, // The batch has already finished.
    Aborted, // A prior staging failure invalidated this batch.
    CleanupFailed, // No changes remain published, but scratch data remains.
    RecoveryRequired, // Rollback was incomplete. Preserve recovery files.
    CommittedCleanupFailed // All changes published. Do not repeat the operation.
};

// A typed result with distinct success and failure arms.
template <class Value>
using StoreResult = outcome::Outcome<Value, StoreError>;
// Successful mutation without a return value.
using StoreStatus = StoreResult<std::monostate>;

// True when the entire commit is visible, even if cleanup still needs attention.
// RecoveryRequired can indicate partial visibility and requires inspection before retry.
[[nodiscard]] inline bool published(const StoreStatus& commit_result)
{
    return commit_result || *commit_result.error() == StoreError::CommittedCleanupFailed;
}

} // namespace rots::storage_ports
