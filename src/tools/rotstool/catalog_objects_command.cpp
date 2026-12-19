#include "catalog_objects_command.h"

#include "rots/catalog_exporters/object_catalog.h"
#include "rots/diagnostic_log/null_logger.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/world_files.h"
#include "rots/world_catalog/world_compiler.h"
#include "rotstool_command.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <system_error>

namespace rotstool {
namespace {

    namespace disk = std::filesystem;

    constexpr int MAX_STAGING_ATTEMPTS = 16;
    constexpr const char* STAGED_FILENAME = "objects.html";

    void report_failure(std::ostream& err, const char* stage, const std::string& item,
        const char* reason, const std::string& recovery = { })
    {
        err << "ERROR catalog objects stage=" << stage << " item=" << item
            << " reason=" << reason;
        if (!recovery.empty()) {
            err << " recovery=" << recovery;
        }
        err << '\n';
    }

    struct Request {
        std::string lib;
        std::string output;
        std::string keywords;
    };

    bool parse_arguments(const std::vector<std::string>& arguments, Request& out_request)
    {
        bool seen_lib = false;
        bool seen_output = false;
        std::string keywords;

        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const std::string& token = arguments[index];
            if (token == "--lib") {
                if (seen_lib || index + 1 >= arguments.size()) {
                    return false;
                }
                const std::string& value = arguments[++index];
                if (value.empty() || value.rfind("--", 0) == 0) {
                    return false;
                }
                out_request.lib = value;
                seen_lib = true;
            } else if (token == "--output") {
                if (seen_output || index + 1 >= arguments.size()) {
                    return false;
                }
                const std::string& value = arguments[++index];
                if (value.empty() || value.rfind("--", 0) == 0) {
                    return false;
                }
                out_request.output = value;
                seen_output = true;
            } else if (token.rfind("--", 0) == 0) {
                return false;
            } else {
                if (!keywords.empty()) {
                    keywords.push_back(' ');
                }
                keywords.append(token);
            }
        }

        if (!seen_lib || !seen_output || keywords.empty()) {
            return false;
        }
        out_request.keywords = std::move(keywords);
        return true;
    }

    // Rejects raw ".." segments, canonicalizes ancestors above the boundary directory (so symlinked
    // system prefixes like macOS /tmp work), and refuses a symlink at the boundary directory itself.
    bool resolve_non_symlink_boundary(const disk::path& path, disk::path& out_canonical)
    {
        for (const auto& part : path) {
            if (part == "..") {
                return false;
            }
        }
        disk::path trimmed = path.lexically_normal();
        if (!trimmed.has_filename() && trimmed != trimmed.root_path()) {
            trimmed = trimmed.parent_path();
        }
        disk::path candidate = trimmed;
        if (trimmed != trimmed.root_path()) {
            const disk::path parent = trimmed.parent_path();
            const disk::path name = trimmed.filename();
            if (!parent.empty()) {
                std::error_code error;
                const disk::path canonical_parent = disk::weakly_canonical(parent, error);
                if (error) {
                    return false;
                }
                candidate = canonical_parent / name;
            }
        }
        disk::path current;
        for (const auto& part : candidate) {
            current /= part;
            if (part.empty() || part == candidate.root_name()
                || part == candidate.root_directory() || part == ".") {
                continue;
            }
            std::error_code error;
            const auto status = disk::symlink_status(current, error);
            if (error == std::errc::no_such_file_or_directory) {
                out_canonical = candidate;
                return true;
            }
            if (error || disk::is_symlink(status)) {
                return false;
            }
        }
        out_canonical = candidate;
        return true;
    }

    // True when child is neither equal to ancestor nor nested beneath it (using physical identity).
    bool excludes_ancestor(disk::path child, const disk::path& ancestor)
    {
        for (;;) {
            std::error_code error;
            if (disk::equivalent(child, ancestor, error) || error) {
                return false;
            }
            const auto parent = child.parent_path();
            if (child == parent) {
                return true;
            }
            child = parent;
        }
    }

    bool is_private_directory(const disk::path& directory)
    {
#ifndef _WIN32
        std::error_code error;
        const auto status = disk::symlink_status(directory, error);
        if (error || !disk::is_directory(status) || disk::is_symlink(status)) {
            return false;
        }
        constexpr auto exposed = disk::perms::group_all | disk::perms::others_all;
        return (status.permissions() & exposed) == disk::perms::none;
#else
        // std::filesystem permissions cannot establish Windows ACL privacy.
        static_cast<void>(directory);
        return false;
#endif
    }

    std::string generate_staging_name()
    {
        std::random_device device;
        const std::uint64_t high = static_cast<std::uint64_t>(device());
        const std::uint64_t low = static_cast<std::uint64_t>(device());
        std::ostringstream name;
        name << ".rots-catalog-" << std::hex << std::setfill('0')
             << std::setw(8) << high << std::setw(8) << low;
        return name.str();
    }

    bool reserve_staging_dir(const disk::path& parent, disk::path& out_dir, std::string& out_name)
    {
        for (int attempt = 0; attempt < MAX_STAGING_ATTEMPTS; ++attempt) {
            const std::string name = generate_staging_name();
            const disk::path candidate = parent / name;
            std::error_code error;
            const bool created = disk::create_directory(candidate, error);
            if (created && !error) {
                disk::permissions(candidate, disk::perms::owner_all, error);
                if (error) {
                    std::error_code cleanup_error;
                    disk::remove(candidate, cleanup_error);
                    return false;
                }
                out_dir = candidate;
                out_name = name;
                return true;
            }
            if (error && error != std::errc::file_exists) {
                return false;
            }
        }
        return false;
    }

    bool remove_entry(const disk::path& path, const CatalogObjectsHooks& hooks,
        std::error_code& out_error)
    {
        out_error.clear();
        const auto status = disk::symlink_status(path, out_error);
        if (out_error == std::errc::no_such_file_or_directory) {
            out_error.clear();
            return true;
        }
        if (out_error || disk::is_symlink(status)) {
            if (!out_error) {
                out_error = std::make_error_code(std::errc::too_many_symbolic_link_levels);
            }
            return false;
        }
        if (hooks.remove_staging_entry) {
            return hooks.remove_staging_entry(path, out_error);
        }
        return disk::remove(path, out_error) && !out_error;
    }

    // Cleans staged file and staging directory; returns false if either could not be removed.
    bool cleanup_staging(const disk::path& staging_dir, const disk::path& staged_file,
        const CatalogObjectsHooks& hooks)
    {
        std::error_code file_error;
        const bool file_ok = remove_entry(staged_file, hooks, file_error);
        std::error_code dir_error;
        const bool dir_ok = remove_entry(staging_dir, hooks, dir_error);
        return file_ok && dir_ok;
    }

    bool file_matches_bytes(const disk::path& file_path, const std::string& expected)
    {
        std::ifstream input(file_path, std::ios::binary);
        if (!input.is_open()) {
            return false;
        }
        const std::istreambuf_iterator<char> input_begin(input);
        const std::istreambuf_iterator<char> input_end;
        const bool equal = std::equal(input_begin, input_end, expected.begin(), expected.end());
        return equal && !input.bad();
    }

} // namespace

int run_catalog_objects(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err)
{
    return run_catalog_objects_with_hooks(arguments, out, err, CatalogObjectsHooks { });
}

int run_catalog_objects_with_hooks(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err, const CatalogObjectsHooks& hooks)
{
    Request request;
    if (!parse_arguments(arguments, request)) {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }

    const auto selection = rots::catalog_exporters::select_tables(request.keywords);
    if (!selection) {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }

    disk::path lib_root(request.lib);
    const disk::path raw_output_path(request.output);
    const disk::path leaf = raw_output_path.filename();
    if (leaf.empty() || leaf == "." || leaf == "..") {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }
    const disk::path raw_output_parent = raw_output_path.parent_path();
    if (raw_output_parent.empty()) {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }

    disk::path canonical_lib;
    disk::path output_parent;
    if (!lib_root.is_absolute() || !raw_output_path.is_absolute()
        || !resolve_non_symlink_boundary(lib_root, canonical_lib)
        || !resolve_non_symlink_boundary(raw_output_parent, output_parent)) {
        report_failure(err, "preflight", "path", "UNSAFE_OR_SYMLINK_PATH");
        return EXIT_CODE_FAILURE;
    }
    lib_root = std::move(canonical_lib);
    const disk::path output_path = output_parent / leaf;

    std::error_code status_error;
    const auto lib_status = disk::symlink_status(lib_root, status_error);
    if (status_error || !disk::is_directory(lib_status) || disk::is_symlink(lib_status)) {
        report_failure(err, "preflight", "lib", "SOURCE_NOT_AVAILABLE");
        return EXIT_CODE_FAILURE;
    }

    if (!is_private_directory(output_parent)) {
        report_failure(err, "preflight", "output", "PRIVATE_DIRECTORY_REQUIRED");
        return EXIT_CODE_FAILURE;
    }

    if (!excludes_ancestor(output_parent, lib_root)) {
        report_failure(err, "preflight", "output", "OUTPUT_INSIDE_SOURCE");
        return EXIT_CODE_FAILURE;
    }

    status_error.clear();
    const auto output_status = disk::symlink_status(output_path, status_error);
    if (status_error != std::errc::no_such_file_or_directory || disk::exists(output_status)) {
        report_failure(err, "preflight", "output", "OUTPUT_ALREADY_EXISTS");
        return EXIT_CODE_FAILURE;
    }

    // Load the world read-only with the null logger so input text never reaches stderr or logs.
    rots::diagnostic_log::NullLogger null_logger;
    rots::storage_fs::AtomicFileStore store(lib_root, null_logger);
    rots::storage_fs::WorldFiles world_files(store, null_logger);
    const auto compiled = rots::world_catalog::WorldCompiler::compile(world_files, null_logger);
    if (!compiled) {
        report_failure(err, "load", "world", "WORLD_LOAD_FAILED");
        return EXIT_CODE_FAILURE;
    }

    // Render in memory first so readback compares against expected bytes instead of the same inode.
    std::ostringstream rendered_buffer;
    const auto rendered = rots::catalog_exporters::render_objects(
        compiled.value()->tables().objects, *selection.value(), rendered_buffer, nullptr);
    if (!rendered) {
        const auto failure = *rendered.error();
        const char* reason = "RENDER_FAILED";
        std::string item = "catalog";
        if (failure.category == rots::catalog_exporters::CatalogError::UNSUPPORTED_OBJECT) {
            reason = "UNSUPPORTED_OBJECT";
            item = failure.ordinal ? ("object#" + std::to_string(*failure.ordinal)) : "object";
        } else if (failure.category == rots::catalog_exporters::CatalogError::OUTPUT_FAILED) {
            reason = "OUTPUT_WRITE_FAILED";
        } else if (failure.category == rots::catalog_exporters::CatalogError::INVALID_SELECTION) {
            reason = "INVALID_SELECTION";
        }
        report_failure(err, "render", item, reason);
        return EXIT_CODE_FAILURE;
    }

    const std::string expected_html = rendered_buffer.str();
    disk::path staging_dir;
    std::string staging_name;
    if (!reserve_staging_dir(output_parent, staging_dir, staging_name)) {
        report_failure(err, "stage", "directory", "STAGING_CREATE_FAILED");
        return EXIT_CODE_FAILURE;
    }

    const disk::path staged_file = staging_dir / STAGED_FILENAME;
    std::ofstream stream(staged_file, std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        const bool clean = cleanup_staging(staging_dir, staged_file, hooks);
        report_failure(err, "stage", "file", "STAGING_OPEN_FAILED",
            clean ? "" : ("remove " + staging_name + " manually"));
        return EXIT_CODE_FAILURE;
    }

    stream.write(expected_html.data(), static_cast<std::streamsize>(expected_html.size()));
    stream.flush();
    stream.close();

    if (stream.fail()) {
        const bool clean = cleanup_staging(staging_dir, staged_file, hooks);
        report_failure(err, "stage", "file", "OUTPUT_CLOSE_FAILED",
            clean ? "" : ("remove " + staging_name + " manually"));
        return EXIT_CODE_FAILURE;
    }

    std::error_code perm_error;
    disk::permissions(staged_file, disk::perms::owner_read | disk::perms::owner_write, perm_error);
    if (perm_error) {
        const bool clean = cleanup_staging(staging_dir, staged_file, hooks);
        report_failure(err, "stage", "file", "STAGING_PERMISSION_FAILED",
            clean ? "" : ("remove " + staging_name + " manually"));
        return EXIT_CODE_FAILURE;
    }

    if (hooks.before_link) {
        hooks.before_link(output_path);
    }

    std::error_code link_error;
    if (hooks.create_link) {
        hooks.create_link(staged_file, output_path, link_error);
    } else {
        disk::create_hard_link(staged_file, output_path, link_error);
    }
    if (link_error) {
        const bool clean = cleanup_staging(staging_dir, staged_file, hooks);
        const char* reason = (link_error == std::errc::file_exists)
            ? "OUTPUT_ALREADY_EXISTS"
            : "HARD_LINK_FAILED";
        report_failure(err, "publish", "output", reason,
            clean ? "" : ("remove " + staging_name + " manually"));
        return EXIT_CODE_FAILURE;
    }

    if (hooks.after_link_before_verify) {
        hooks.after_link_before_verify(output_path);
    }

    std::error_code verify_error;
    const auto published_status = disk::symlink_status(output_path, verify_error);
    const bool same_identity = !verify_error && disk::is_regular_file(published_status)
        && !disk::is_symlink(published_status)
        && disk::equivalent(staged_file, output_path, verify_error) && !verify_error;
    const bool content_ok = same_identity
        && (hooks.verify_content
                ? hooks.verify_content(staged_file, output_path)
                : file_matches_bytes(output_path, expected_html));

    if (!content_ok) {
        // Only remove output_path when proven to be a non-symlink matching our staged file.
        std::error_code rollback_status_error;
        const auto rollback_status = disk::symlink_status(output_path, rollback_status_error);
        const bool owned_leaf = !rollback_status_error
            && !disk::is_symlink(rollback_status)
            && disk::is_regular_file(rollback_status)
            && disk::equivalent(staged_file, output_path, rollback_status_error)
            && !rollback_status_error;
        bool leaf_removed = false;
        if (owned_leaf) {
            std::error_code unlink_error;
            leaf_removed = disk::remove(output_path, unlink_error) && !unlink_error;
        }
        const bool staging_clean = cleanup_staging(staging_dir, staged_file, hooks);
        std::string recovery;
        if (!owned_leaf) {
            recovery = "output_changed_leave_for_manual_recovery";
        } else if (!leaf_removed) {
            recovery = "partial_output_remains_inspect_manually";
        }
        if (!staging_clean) {
            if (!recovery.empty()) {
                recovery += "; ";
            }
            recovery += "remove " + staging_name + " manually";
        }
        report_failure(err, "verify", "output", "READBACK_VERIFICATION_FAILED", recovery);
        return EXIT_CODE_FAILURE;
    }

    const auto& report = *rendered.value();
    out << "tables=" << report.tables
        << " entries=" << report.entries
        << " problems=" << report.problems.size()
        << " matches=" << selection.value()->matches << '\n';

    if (!cleanup_staging(staging_dir, staged_file, hooks)) {
        err << "WARNING catalog objects stage=cleanup item=" << staging_name
            << " reason=STAGING_CLEANUP_FAILED"
            << " recovery=Verified output kept; remove " << staging_name
            << " manually without retrying.\n";
    }
    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
