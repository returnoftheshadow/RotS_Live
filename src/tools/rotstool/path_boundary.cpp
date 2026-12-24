#include "path_boundary.h"

namespace rotstool::paths {
namespace {

namespace disk = std::filesystem;
using Result = rots::outcome::Outcome<disk::path, BoundaryError>;

// True when the native path representation contains an embedded NUL character.
bool has_embedded_nul(const disk::path& path) noexcept
{
    const disk::path::string_type& native = path.native();
    return native.find(disk::path::value_type {}) != disk::path::string_type::npos;
}

// Rejects raw ".." segments before any canonicalization so "symlink/.." never resolves silently.
bool has_parent_traversal(const disk::path& path)
{
    for (const disk::path& component : path) {
        if (component == "..") {
            return true;
        }
    }
    return false;
}

// Checks every component from root through candidate to refuse symbolic links at or below the
// boundary after ancestors above it have already been canonicalized.
Result verify_no_boundary_symlink(const disk::path& candidate, LeafExistencePolicy leaf_policy,
    const StatusInspector& inspect_status)
{
    disk::path current;
    const disk::path root_name = candidate.root_name();
    const disk::path root_dir = candidate.root_directory();
    bool first = true;
    for (const disk::path& part : candidate) {
        if (part.empty() || part == ".") {
            continue;
        }

        if (part == "..") {
            return Result::failure({ "Path traversal segment '..' is not allowed.", {} });
        }

        if (first) {
            current = part;
            first = false;
        } else {
            current /= part;
        }

        if (part == root_name || part == root_dir) {
            continue;
        }

        std::error_code error;
        disk::file_status status;
        if (inspect_status) {
            status = inspect_status(current, error);
        } else {
            status = disk::symlink_status(current, error);
        }

        if (error == std::errc::no_such_file_or_directory
            || (!error && status.type() == disk::file_type::not_found)) {
            if (leaf_policy == LeafExistencePolicy::MAY_BE_ABSENT) {
                return Result::success(candidate);
            }
            return Result::failure({ "Path does not exist.", error });
        }

        if (error) {
            return Result::failure({ "Could not inspect path component.", error });
        }

        if (status.type() == disk::file_type::symlink) {
            return Result::failure(
                { "Symbolic links are not permitted at or below the boundary path.", {} });
        }
    }

    if (first) {
        return Result::failure({ "Path is empty.", {} });
    }
    return Result::success(candidate);
}

} // namespace

rots::outcome::Outcome<disk::path, BoundaryError>
resolve_boundary_path(const disk::path& raw_path, BoundaryOptions options,
    const StatusInspector& inspect_status)
{
    const bool is_empty = raw_path.empty();
    const bool contains_nul = has_embedded_nul(raw_path);
    if (is_empty || contains_nul) {
        return Result::failure({ "Path is empty or contains an embedded NUL character.", {} });
    }

    if (options.relative_policy == RelativePathPolicy::REQUIRE_ABSOLUTE
        && !raw_path.is_absolute()) {
        return Result::failure({ "Path must be absolute.", {} });
    }

    if (has_parent_traversal(raw_path)) {
        return Result::failure({ "Path traversal segment '..' is not allowed.", {} });
    }

    std::error_code error;
    const disk::path absolute = disk::absolute(raw_path, error);
    if (error) {
        return Result::failure({ "Could not resolve path.", error });
    }

    if (has_parent_traversal(absolute)) {
        return Result::failure({ "Path traversal segment '..' is not allowed.", {} });
    }

    disk::path trimmed = absolute.lexically_normal();
    // lexically_normal() can leave a trailing separator when the input ends with '/'.
    const bool missing_filename = !trimmed.has_filename();
    const disk::path trimmed_root = trimmed.root_path();
    if (missing_filename && trimmed != trimmed_root) {
        trimmed = trimmed.parent_path();
    }

    disk::path candidate = trimmed;
    if (trimmed != trimmed.root_path()) {
        const disk::path parent = trimmed.parent_path();
        const disk::path leaf = trimmed.filename();
        if (!parent.empty()) {
            const disk::path canonical_parent = disk::weakly_canonical(parent, error);
            if (error) {
                return Result::failure({ "Could not resolve parent directory path.", error });
            }
            candidate = canonical_parent / leaf;
        }
    }

    return verify_no_boundary_symlink(candidate, options.leaf_policy, inspect_status);
}

} // namespace rotstool::paths
