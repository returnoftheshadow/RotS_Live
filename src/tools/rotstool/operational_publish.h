#ifndef ROTS_OPERATIONAL_PUBLISH_H
#define ROTS_OPERATIONAL_PUBLISH_H

#include "operational_import_report.h"
#include "publish_once.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "validated_import.h"

namespace rotstool::operational {
namespace publication_exit = rotstool::publication_exit;
using rotstool::publish_once;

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

} // namespace rotstool::operational

#endif
