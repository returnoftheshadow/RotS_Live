#ifndef ROTS_OPERATIONAL_PREFLIGHT_H
#define ROTS_OPERATIONAL_PREFLIGHT_H

#include "operational_import_report.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "validated_import.h"

namespace rotstool::operational {

// Read a frozen, confirmed Jammy snapshot. Return no staged data on any refusal.
// Supply an empty report and the same physical paths used to construct the stores.
[[nodiscard]] std::optional<ValidatedImport> preflight(
    rots::storage_fs::AtomicFileStore& source, const std::filesystem::path& source_root,
    rots::storage_fs::AtomicFileStore& destination, const std::filesystem::path& destination_root,
    ImportReport& report);

} // namespace rotstool::operational
#endif
