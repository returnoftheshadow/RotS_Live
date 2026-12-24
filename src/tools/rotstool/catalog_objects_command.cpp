#include "catalog_objects_command.h"

#include "import_roots.h"
#include "path_boundary.h"
#include "rots/catalog_exporters/object_catalog.h"
#include "rots/diagnostic_log/null_logger.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/world_files.h"
#include "rots/world_catalog/world_compiler.h"
#include "rotstool_command.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace rotstool {
namespace {

    namespace disk = std::filesystem;

    // docs/rotstool.md tells operators to look for this name after a failed cleanup.
    constexpr std::string_view STAGING_PREFIX = ".rots-catalog-";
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

    std::string staging_advice(const publication::CleanupReport& report)
    {
        return report.staging_left ? "remove " + report.safe_locator + " manually" : "";
    }

    // Writes, flushes and closes the page. Returns the failure reason, or nullptr.
    const char* write_page(const disk::path& staged_file, const std::string& html)
    {
        std::ofstream stream(staged_file, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            return "STAGING_OPEN_FAILED";
        }
        stream.write(html.data(), static_cast<std::streamsize>(html.size()));
        stream.flush();
        stream.close();
        return stream.fail() ? "OUTPUT_CLOSE_FAILED" : nullptr;
    }

    // Stages the page as a closed, owner-only file. Returns the failure reason, or nullptr.
    const char* stage_page(publication::PrivateStaging& staging, const std::string& html)
    {
        const rots::outcome::Outcome<disk::path, publication::PublicationError> staged_file = staging.prepare_file(STAGED_FILENAME);
        if (!staged_file) {
            return "STAGING_OPEN_FAILED";
        }
        if (const char* reason = write_page(*staged_file.value(), html)) {
            return reason;
        }
        return staging.seal_file(STAGED_FILENAME) ? nullptr : "STAGING_PERMISSION_FAILED";
    }

    // What the operator must do after a page that failed verification was rolled back.
    std::string rollback_advice(const publication::CleanupReport& report)
    {
        std::string advice;
        if (report.output_not_ours) {
            advice = "output_changed_leave_for_manual_recovery";
        } else if (report.output_left) {
            advice = "partial_output_remains_inspect_manually";
        }
        if (!advice.empty() && report.staging_left) {
            advice += "; ";
        }
        return advice + staging_advice(report);
    }

} // namespace

int run_catalog_objects(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err)
{
    return run_catalog_objects_with_ops(
        arguments, out, err, publication::PublicationOps::system());
}

int run_catalog_objects_with_ops(const std::vector<std::string>& arguments,
    std::ostream& out, std::ostream& err, const publication::PublicationOps& ops)
{
    Request request;
    if (!parse_arguments(arguments, request)) {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }

    const rots::outcome::Outcome<rots::catalog_exporters::CatalogSelection, rots::catalog_exporters::CatalogFailure> selection =
        rots::catalog_exporters::select_tables(request.keywords);
    if (!selection) {
        err << CATALOG_OBJECTS_USAGE << '\n';
        return EXIT_CODE_USAGE;
    }

    const bool lib_has_nul = request.lib.find('\0') != std::string::npos;
    const bool output_has_nul = request.output.find('\0') != std::string::npos;
    if (lib_has_nul || output_has_nul) {
        report_failure(err, "preflight", "path", "UNSAFE_OR_SYMLINK_PATH");
        return EXIT_CODE_FAILURE;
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
    if (!publication::is_safe_single_name(leaf.string())) {
        report_failure(err, "preflight", "path", "UNSAFE_OR_SYMLINK_PATH");
        return EXIT_CODE_FAILURE;
    }

    const paths::BoundaryOptions boundary_options {
        paths::RelativePathPolicy::REQUIRE_ABSOLUTE,
        paths::LeafExistencePolicy::MAY_BE_ABSENT,
    };
    const rots::outcome::Outcome<disk::path, paths::BoundaryError> canonical_lib = paths::resolve_boundary_path(lib_root, boundary_options);
    const rots::outcome::Outcome<disk::path, paths::BoundaryError> canonical_output_parent =
        paths::resolve_boundary_path(raw_output_parent, boundary_options);
    if (!canonical_lib || !canonical_output_parent) {
        report_failure(err, "preflight", "path", "UNSAFE_OR_SYMLINK_PATH");
        return EXIT_CODE_FAILURE;
    }
    lib_root = *canonical_lib.value();
    const disk::path output_parent = *canonical_output_parent.value();
    const disk::path output_path = output_parent / leaf;

    std::error_code status_error;
    const disk::file_status lib_status = disk::symlink_status(lib_root, status_error);
    if (status_error || !disk::is_directory(lib_status) || disk::is_symlink(lib_status)) {
        report_failure(err, "preflight", "lib", "SOURCE_NOT_AVAILABLE");
        return EXIT_CODE_FAILURE;
    }

    if (!is_private_directory(output_parent)) {
        report_failure(err, "preflight", "output", "PRIVATE_DIRECTORY_REQUIRED");
        return EXIT_CODE_FAILURE;
    }

    if (!is_outside(output_parent, lib_root)) {
        report_failure(err, "preflight", "output", "OUTPUT_INSIDE_SOURCE");
        return EXIT_CODE_FAILURE;
    }

    const disk::file_status output_status = ops.symlink_status(output_path, status_error);
    if (output_status.type() != disk::file_type::not_found) {
        report_failure(err, "preflight", "output", "OUTPUT_ALREADY_EXISTS");
        return EXIT_CODE_FAILURE;
    }

    // Load the world read-only with the null logger so input text never reaches stderr or logs.
    rots::diagnostic_log::NullLogger null_logger;
    rots::storage_fs::AtomicFileStore store(lib_root, null_logger);
    rots::storage_fs::WorldFiles world_files(store, null_logger);
    const rots::storage_ports::StoreResult<rots::world_catalog::WorldCatalog> compiled =
        rots::world_catalog::WorldCompiler::compile(world_files, null_logger);
    if (!compiled) {
        report_failure(err, "load", "world", "WORLD_LOAD_FAILED");
        return EXIT_CODE_FAILURE;
    }

    // Render in memory first so readback compares against expected bytes instead of the same inode.
    std::ostringstream rendered_buffer;
    const rots::outcome::Outcome<rots::catalog_exporters::CatalogReport, rots::catalog_exporters::CatalogFailure> rendered = rots::catalog_exporters::render_objects(
        compiled.value()->tables().objects, *selection.value(), rendered_buffer, nullptr);
    if (!rendered) {
        const rots::catalog_exporters::CatalogFailure failure = *rendered.error();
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
    publication::PrivateStaging staging;
    if (!staging.reserve(output_parent, ops, STAGING_PREFIX)) {
        report_failure(err, "stage", "directory", "STAGING_CREATE_FAILED");
        return EXIT_CODE_FAILURE;
    }

    if (const char* reason = stage_page(staging, expected_html)) {
        report_failure(err, "stage", "file", reason, staging_advice(staging.rollback()));
        return EXIT_CODE_FAILURE;
    }

    const rots::outcome::Outcome<std::monostate, publication::PublicationError> published = staging.publish_file(STAGED_FILENAME, output_path);
    if (!published) {
        const char* reason = published.error()->code == std::errc::file_exists
            ? "OUTPUT_ALREADY_EXISTS"
            : "HARD_LINK_FAILED";
        report_failure(err, "publish", "output", reason, staging_advice(staging.rollback()));
        return EXIT_CODE_FAILURE;
    }

    const rots::outcome::Outcome<std::string, publication::PublicationError> read_back = staging.read_back(output_path);
    if (!read_back || *read_back.value() != expected_html) {
        report_failure(err, "verify", "output", "READBACK_VERIFICATION_FAILED",
            rollback_advice(staging.rollback()));
        return EXIT_CODE_FAILURE;
    }

    const rots::catalog_exporters::CatalogReport& report = *rendered.value();
    out << "tables=" << report.tables
        << " entries=" << report.entries
        << " problems=" << report.problems.size()
        << " matches=" << selection.value()->matches << '\n';

    const publication::CleanupReport cleaned = staging.cleanup_staging();
    if (cleaned.staging_left) {
        err << "WARNING catalog objects stage=cleanup item=" << cleaned.safe_locator
            << " reason=STAGING_CLEANUP_FAILED"
            << " recovery=Verified output kept; remove " << cleaned.safe_locator
            << " manually without retrying.\n";
    }
    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
