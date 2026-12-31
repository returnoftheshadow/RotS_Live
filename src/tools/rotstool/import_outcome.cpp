#include "import_outcome.h"
#include <cstddef>
#include <iterator>

namespace rotstool {
using rots::storage_ports::StoreError;
namespace {
    // Indexed by exit code.
    constexpr PublicationDecision DECISIONS[] = {
        { "publication=complete cleanup=clean verification=passed", "Keep the verified result private for review." },
        { "publication=none cleanup=clean verification=not_run", "No files were published. Correct the input or environment and retry with an empty destination." },
        { "publication=none cleanup=not_needed verification=not_run", "Check command usage." },
        { "publication=none cleanup=pending verification=not_run", "Inspect the remaining scratch files before any further action." },
        { "publication=uncertain cleanup=unknown verification=not_run", "Preserve the entire destination for recovery. Do not retry." },
        { "publication=complete cleanup=pending verification=passed", "Inspect remaining scratch files. Do not retry." },
        { "publication=complete cleanup=clean verification=failed", "Quarantine the result for comparison. Do not use or retry." },
        { "publication=complete cleanup=pending verification=failed", "Quarantine the result and inspect remaining scratch files. Do not use or retry." }
    };
} // namespace

const PublicationDecision* publication_decision(int code) noexcept
{
    if (code < 0 || static_cast<std::size_t>(code) >= std::size(DECISIONS)) {
        return nullptr;
    }
    return &DECISIONS[code];
}

std::string_view label(Phase value)
{
    switch (value) {
    case Phase::SOURCE:
        return "source";
    case Phase::DESTINATION:
        return "destination";
    case Phase::VALIDATE:
        return "validate";
    case Phase::OPEN:
        return "open";
    case Phase::STAGE:
        return "stage";
    case Phase::COMMIT:
        return "commit";
    case Phase::VERIFY:
        return "verify";
    }
    return "unknown";
}

std::string_view label(StoreError value)
{
    switch (value) {
    case StoreError::NOT_FOUND:
        return "NOT_FOUND";
    case StoreError::ALREADY_EXISTS:
        return "ALREADY_EXISTS";
    case StoreError::CONFLICT:
        return "CONFLICT";
    case StoreError::CORRUPT_DATA:
        return "CORRUPT_DATA";
    case StoreError::INVALID_ARGUMENT:
        return "INVALID_ARGUMENT";
    case StoreError::IO_FAILURE:
        return "IO_FAILURE";
    case StoreError::TRANSACTION_CLOSED:
        return "TRANSACTION_CLOSED";
    case StoreError::ABORTED:
        return "ABORTED";
    case StoreError::CLEANUP_FAILED:
        return "CLEANUP_FAILED";
    case StoreError::RECOVERY_REQUIRED:
        return "RECOVERY_REQUIRED";
    case StoreError::INDEX_STALE:
        return "INDEX_STALE";
    case StoreError::COMMITTED_CLEANUP_FAILED:
        return "COMMITTED_CLEANUP_FAILED";
    }
    return "unknown";
}

} // namespace rotstool
