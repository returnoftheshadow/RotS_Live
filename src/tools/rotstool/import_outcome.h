#ifndef ROTS_ROTSTOOL_IMPORT_OUTCOME_H
#define ROTS_ROTSTOOL_IMPORT_OUTCOME_H

#include "rots/storage_ports/store_result.h"
#include <string_view>

// Steps and exit decisions every offline import shares.
namespace rotstool {

// The step active when the failure was observed.
enum class Phase {
    SOURCE, // Snapshot inventory or read.
    DESTINATION, // Scratch root inspection.
    VALIDATE, // Layout, values and budgets.
    OPEN, // Begin a single batch.
    STAGE, // Queue one output artifact.
    COMMIT, // Publish or roll back the batch.
    VERIFY // Reopen and compare the result.
};
// Publication decisions exposed by the command. Usage errors never reach publication.
namespace publication_exit {
    inline constexpr int VERIFIED = 0; // All targets verified and cleanup complete.
    inline constexpr int REFUSED = 1; // No changes remain.
    inline constexpr int UNPUBLISHED_CLEANUP = 3; // No targets published, scratch remains.
    inline constexpr int UNCERTAIN = 4; // Recovery requires inspection of the entire tree.
    inline constexpr int VERIFIED_CLEANUP = 5; // Verified targets, scratch remains.
    inline constexpr int UNVERIFIED = 6; // Published with clean scratch but failed readback.
    inline constexpr int UNVERIFIED_CLEANUP = 7; // Published, cleanup and readback both failed.
}

// What one exit code means. Both texts describe the same outcome.
struct PublicationDecision {
    std::string_view states; // Publication, cleanup and readback results.
    std::string_view advice; // Action safe for this combination.
};

// Return the meaning of an exit code from 0 to 7, or null for any other.
[[nodiscard]] const PublicationDecision* publication_decision(int code) noexcept;

// Return the report word for a step or a storage failure.
[[nodiscard]] std::string_view label(Phase value);
[[nodiscard]] std::string_view label(rots::storage_ports::StoreError value);

} // namespace rotstool

#endif
