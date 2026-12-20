#ifndef ROTS_ROTSTOOL_PATH_BOUNDARY_H
#define ROTS_ROTSTOOL_PATH_BOUNDARY_H

#include "rots/outcome/outcome.h"

#include <filesystem>
#include <functional>
#include <string>
#include <system_error>

namespace rotstool::paths {

// Whether relative boundary paths are accepted or rejected.
enum class RelativePathPolicy {
    ALLOW_RELATIVE,
    REQUIRE_ABSOLUTE,
};

// Whether the leaf entry itself must already exist on disk.
enum class LeafExistencePolicy {
    MUST_EXIST,
    MAY_BE_ABSENT,
};

// Options controlling how resolve_boundary_path validates a path.
struct BoundaryOptions {
    // Controls whether relative inputs are resolved against the current directory or rejected.
    RelativePathPolicy relative_policy = RelativePathPolicy::ALLOW_RELATIVE;
    // Controls whether a non-existent leaf entry is accepted or rejected.
    LeafExistencePolicy leaf_policy = LeafExistencePolicy::MUST_EXIST;
};

// Failure detail from resolving a boundary path (free of user or path secrets).
struct BoundaryError {
    std::string reason; // Fixed sanitized diagnostic message.
    std::error_code code; // Underlying platform error, if any.
};

// Callback matching std::filesystem::symlink_status for post-canonicalization component checks.
// Note: absolute() and weakly_canonical() still consult the host filesystem directly.
using StatusInspector = std::function<std::filesystem::file_status(
    const std::filesystem::path&, std::error_code&)>;

// Validates raw_path, canonicalizes symlinked ancestors above the boundary (such as macOS /tmp,
// /var, or operator workspace links), and rejects empty paths, embedded NULs, raw ".." segments,
// and symlinks at or below the boundary leaf. When inspect_status is non-empty, component
// inspection uses it instead of std::filesystem::symlink_status directly.
// Note: portable std::filesystem cannot eliminate path-based TOCTOU; trusted operator-controlled
// parent directories remain a prerequisite.
[[nodiscard]] rots::outcome::Outcome<std::filesystem::path, BoundaryError>
resolve_boundary_path(const std::filesystem::path& raw_path, BoundaryOptions options = {},
    const StatusInspector& inspect_status = {});

} // namespace rotstool::paths

#endif // ROTS_ROTSTOOL_PATH_BOUNDARY_H
