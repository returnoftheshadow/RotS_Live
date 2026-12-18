#ifndef ROTS_OPERATIONAL_PUBLISH_H
#define ROTS_OPERATIONAL_PUBLISH_H

#include "operational_import_report.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "validated_import.h"

namespace rotstool::operational {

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

// Publish a complete preflighted import into an exclusively owned empty destination.
// The bound report and target order must match the input. Return the command exit code
// after verification or, on failure, the last safe recovery decision.
[[nodiscard]] int publish(const ValidatedImport& input, rots::storage_fs::AtomicFileStore& destination,
    ImportReport& report) noexcept;

// Check committed values, canonical bytes and inventory. Use IGNORE only after committed
// cleanup failure. Propagate exceptions so the caller can preserve the publication outcome.
[[nodiscard]] bool verify_publication(const ValidatedImport& input,
    rots::storage_fs::AtomicFileStore& destination, ImportReport& report,
    rots::storage_fs::ReservationPolicy policy);

// Run the command's transaction boundary. Stage receives one guard and never commits.
// Verify runs exactly once after known publication. Both callbacks are synchronous and
// should bind the report before attempting each operation.
template <class Stage, class Verify>
[[nodiscard]] int publish_once(rots::storage_ports::TransactionCoordinator& destination,
    ImportReport& report, Stage stage, Verify verify) noexcept
{
    using rots::storage_fs::ReservationPolicy;
    using rots::storage_ports::StoreError;
    auto phase = Phase::OPEN;
    auto policy = ReservationPolicy::REJECT;
    int verified = publication_exit::VERIFIED;
    int unverified = publication_exit::UNVERIFIED;
    try {
        report.bind(phase, { });
        const auto before = report.errors();
        const auto opened = destination.begin_write();
        if (!opened) {
            if (report.errors() == before) {
                report.reject("OPEN_FAILED");
            }
            return publication_exit::REFUSED;
        }

        phase = Phase::STAGE;
        report.bind(phase, { });
        auto& batch = **opened.value();
        const auto staged = stage(batch);
        if (!staged) {
            batch.abort();
            if (report.errors() == before) {
                report.reject("STAGE_FAILED");
            }
            return publication_exit::REFUSED;
        }

        phase = Phase::COMMIT;
        report.bind(phase, { });
        const auto result = batch.commit();
        if (!result) {
            if (report.errors() == before) {
                report.reject("COMMIT_FAILED");
            }

            switch (*result.error()) {
            case StoreError::CLEANUP_FAILED:
                return publication_exit::UNPUBLISHED_CLEANUP;
            case StoreError::RECOVERY_REQUIRED:
                return publication_exit::UNCERTAIN;
            case StoreError::COMMITTED_CLEANUP_FAILED:
                policy = ReservationPolicy::IGNORE;
                verified = publication_exit::VERIFIED_CLEANUP;
                unverified = publication_exit::UNVERIFIED_CLEANUP;
                break;
            default:
                return publication_exit::REFUSED;
            }
        }
    } catch (...) {
        report.reject("PUBLICATION_EXCEPTION");
        if (phase == Phase::COMMIT) {
            return publication_exit::UNCERTAIN;
        }
        return publication_exit::REFUSED;
    }

    // Destroy staged payloads before creating readback buffers. A readback exception
    // cannot turn a published batch into a retryable precommit failure.
    report.bind(Phase::VERIFY, { });
    const auto before = report.errors();
    try {
        if (verify(policy) && report.errors() == before) {
            return verified;
        }

        if (report.errors() == before) {
            report.reject("VERIFICATION_FAILED");
        }
    } catch (...) {
        report.complete = false;
        report.reject("VERIFICATION_EXCEPTION");
    }
    return unverified;
}

} // namespace rotstool::operational

#endif
