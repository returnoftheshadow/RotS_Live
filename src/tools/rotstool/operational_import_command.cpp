#include "operational_import_command.h"
#include "operational_preflight.h"
#include "operational_publish.h"
#include "path_boundary.h"
#include "rots/diagnostic_log/null_logger.h"
#include "rotstool_command.h"
#include <ostream>

namespace rotstool {
using namespace operational;
namespace {
    // Borrow argument strings only while the command is running.
    struct Request {
        std::string_view source; // Absolute snapshot root.
        std::string_view destination; // Absolute private scratch root.
        std::string_view producer; // Operator's independent layout confirmation.
    };

    bool parse(const std::vector<std::string>& arguments, Request& out_request)
    {
        if (arguments.size() % 2 != 0) {
            return false;
        }

        for (std::size_t index = 0; index < arguments.size(); index += 2) {
            const std::string& flag = arguments[index];
            const std::string& value = arguments[index + 1];
            if (value.empty() || value.rfind("--", 0) == 0) {
                return false;
            }

            if (flag == "--source" && out_request.source.empty()) {
                out_request.source = value;
            } else if (flag == "--destination" && out_request.destination.empty()) {
                out_request.destination = value;
            } else if (flag == "--producer" && out_request.producer.empty()) {
                out_request.producer = value;
            } else {
                return false;
            }
        }
        return !out_request.source.empty() && !out_request.destination.empty();
    }

    int convert(Request request, ImportReport& report)
    {
        if (request.producer != "jammy-i386") {
            report.complete = false;
            report.reject("CONFIRM_PRODUCER_FROM_SNAPSHOT_RECORDS");
            return EXIT_CODE_FAILURE;
        }
        const paths::BoundaryOptions boundary_options {
            paths::RelativePathPolicy::REQUIRE_ABSOLUTE,
            paths::LeafExistencePolicy::MAY_BE_ABSENT,
        };
        const rots::outcome::Outcome<std::filesystem::path, paths::BoundaryError> resolved_input =
            paths::resolve_boundary_path(request.source, boundary_options);
        if (!resolved_input) {
            report.bind(Phase::SOURCE, {});
            report.complete = false;
            report.reject("INVALID_ROOT_PATH");
            return EXIT_CODE_FAILURE;
        }

        const rots::outcome::Outcome<std::filesystem::path, paths::BoundaryError> resolved_output =
            paths::resolve_boundary_path(request.destination, boundary_options);
        if (!resolved_output) {
            report.bind(Phase::DESTINATION, {});
            report.complete = false;
            report.reject("INVALID_ROOT_PATH");
            return EXIT_CODE_FAILURE;
        }

        const std::filesystem::path& input = *resolved_input.value();
        const std::filesystem::path& output = *resolved_output.value();
        rots::diagnostic_log::NullLogger logger;
        rots::storage_fs::AtomicFileStore source(input, logger, &report);
        rots::storage_fs::AtomicFileStore destination(output, logger, &report);
        const std::optional<ValidatedImport> checked = preflight(source, input, destination, output, report);
        if (!checked) {
            return EXIT_CODE_FAILURE;
        }
        return publish(*checked, destination, report);
    }
} // namespace

int run_operational_import(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
    Request request;
    if (!parse(arguments, request)) {
        try {
            err << OPERATIONAL_IMPORT_USAGE << '\n';
        } catch (...) {
            // Usage remains a refusal even if diagnostics are unavailable.
        }
        return EXIT_CODE_USAGE;
    }

    ImportReport report;
    int code = EXIT_CODE_FAILURE;
    try {
        code = convert(request, report);
    } catch (...) {
        // publish owns every exception after the first write attempt.
        report.complete = false;
        report.reject("PREFLIGHT_EXCEPTION");
    }
    report.print(code, out, err);
    return code;
}
} // namespace rotstool
