#ifndef ROTS_ROTSTOOL_PUBLISH_ONCE_H
#define ROTS_ROTSTOOL_PUBLISH_ONCE_H

#include "import_outcome.h"
#include "rots/storage_fs/atomic_file_store.h"

namespace rotstool {

// Run the command's transaction boundary. Stage receives one guard and never commits.
// Verify runs exactly once after known publication. Both callbacks are synchronous and
// should update the report before attempting each operation. Report collects failures without
// throwing: enter(Phase), errors(), reject(reason) and a complete flag.
template <class Report, class Stage, class Verify>
[[nodiscard]] int publish_once(rots::storage_ports::TransactionCoordinator& destination,
    Report& report, Stage stage, Verify verify) noexcept
{
    using rots::storage_fs::ReservationPolicy;
    using rots::storage_ports::StoreError;
    auto phase = Phase::OPEN;
    auto policy = ReservationPolicy::REJECT;
    int verified = publication_exit::VERIFIED;
    int unverified = publication_exit::UNVERIFIED;
    try {
        report.enter(phase);
        const std::size_t before = report.errors();
        const rots::storage_ports::StoreResult<std::unique_ptr<rots::storage_ports::TransactionGuard>> opened = destination.begin_write();
        if (!opened) {
            if (report.errors() == before) {
                report.reject("OPEN_FAILED");
            }
            return publication_exit::REFUSED;
        }

        phase = Phase::STAGE;
        report.enter(phase);
        rots::storage_ports::TransactionGuard& batch = **opened.value();
        const rots::storage_ports::StoreStatus staged = stage(batch);
        if (!staged) {
            batch.abort();
            if (report.errors() == before) {
                report.reject("STAGE_FAILED");
            }
            return publication_exit::REFUSED;
        }

        phase = Phase::COMMIT;
        report.enter(phase);
        const rots::storage_ports::StoreStatus result = batch.commit();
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
    report.enter(Phase::VERIFY);
    const std::size_t before = report.errors();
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

} // namespace rotstool

#endif
