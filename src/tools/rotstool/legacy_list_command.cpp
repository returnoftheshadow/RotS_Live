#include "legacy_list_command.h"

#include "rots/account_domain/identity_rules.h"
#include "rots/legacy_archive/legacy_character_archive.h"
#include "rotstool_command.h"

#include <filesystem>
#include <optional>
#include <ostream>
#include <system_error>
#include <utility>

namespace rotstool {
namespace {

    // Prefix of every error line emitted by rotstool legacy list.
    constexpr std::string_view MESSAGE_PREFIX = "rotstool legacy list: ";

    // Parsed CLI arguments for one rotstool legacy list invocation.
    struct LegacyListOptions {
        // Lib root containing legacy_archive/.
        std::filesystem::path lib;
        // Character name whose archived bundles are listed.
        std::string character_name;
    };

    // Splits "--opt=val" into ("--opt", "val") or returns (arg, nullopt).
    std::pair<std::string_view, std::optional<std::string_view>> split_option(std::string_view argument)
    {
        const std::size_t equals_position = argument.find('=');
        if (equals_position == std::string_view::npos) {
            return { argument, std::nullopt };
        }

        const std::string_view name = argument.substr(0, equals_position);
        const std::string_view value = argument.substr(equals_position + 1);
        return { name, value };
    }

    // Replaces ASCII control bytes so untrusted filenames cannot spoof TSV lines or terminals.
    std::string sanitize_tsv_field(std::string_view field)
    {
        std::string result;
        result.reserve(field.size());
        for (const char character : field) {
            const unsigned char unsigned_char = static_cast<unsigned char>(character);
            if (unsigned_char < 0x20 || unsigned_char == 0x7f
                || (unsigned_char >= 0x80 && unsigned_char <= 0x9f)) {
                result.push_back('?');
            } else {
                result.push_back(character);
            }
        }

        return result;
    }

    // Parses arguments into out_options; returns false with a diagnostic on bad usage.
    bool parse_legacy_list_options(
        const std::vector<std::string>& arguments, LegacyListOptions& out_options, std::string& out_error_message)
    {
        bool has_lib = false;
        bool has_character = false;
        bool options_ended = false;
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const std::string_view argument = arguments[index];
            if (!options_ended && argument == "--") {
                options_ended = true;
                continue;
            }

            if (options_ended || argument.size() < 2 || argument.front() != '-') {
                if (has_character) {
                    out_error_message = "only one character name may be given.";
                    return false;
                }
                out_options.character_name = std::string(argument);
                has_character = true;
                continue;
            }

            const std::pair<std::string_view, std::optional<std::string_view>> option = split_option(argument);
            if (option.first != "--lib") {
                out_error_message = "unknown option " + std::string(option.first) + ".";
                return false;
            }

            if (has_lib) {
                out_error_message = "--lib may be given only once.";
                return false;
            }

            std::string_view value;
            if (option.second.has_value()) {
                value = *option.second;
            } else if (index + 1 < arguments.size()) {
                ++index;
                value = arguments[index];
            } else {
                out_error_message = "--lib needs a directory.";
                return false;
            }

            if (value.empty()) {
                out_error_message = "--lib needs a directory.";
                return false;
            }

            out_options.lib = std::filesystem::path(value);
            has_lib = true;
        }

        if (!has_lib) {
            out_error_message = "--lib is required.";
            return false;
        }

        if (!has_character) {
            out_error_message = "a character name is required.";
            return false;
        }

        return true;
    }

} // namespace

int run_legacy_list(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
    LegacyListOptions options;
    std::string error_message;
    if (!parse_legacy_list_options(arguments, options, error_message)) {
        const std::string safe_error = sanitize_tsv_field(error_message);
        err << MESSAGE_PREFIX << safe_error << "\n"
            << LEGACY_LIST_USAGE << "\n";
        return EXIT_CODE_USAGE;
    }

    if (const std::optional<rots::account_domain::IdentityError> name_error
            = rots::account_domain::check_character_name(options.character_name);
        name_error.has_value()) {
        const std::string_view error_text = rots::account_domain::describe(*name_error);
        const std::string safe_error = sanitize_tsv_field(error_text);
        err << MESSAGE_PREFIX << safe_error << "\n";
        return EXIT_CODE_FAILURE;
    }

    std::error_code status_error;
    const bool lib_is_directory = std::filesystem::is_directory(options.lib, status_error);
    const std::string safe_lib = sanitize_tsv_field(options.lib.string());
    if (status_error) {
        const std::string status_text = status_error.message();
        err << MESSAGE_PREFIX << "--lib directory '" << safe_lib
            << "' could not be inspected: " << status_text << "\n";
        return EXIT_CODE_FAILURE;
    }

    if (!lib_is_directory) {
        err << MESSAGE_PREFIX << "--lib directory '" << safe_lib
            << "' does not exist or is not a directory.\n";
        return EXIT_CODE_FAILURE;
    }

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(options.lib, options.character_name);
    if (!listed) {
        const legacy_archive::ArchiveFailure& failure = *listed.error();
        const std::string safe_error = sanitize_tsv_field(failure.message);
        err << MESSAGE_PREFIX << safe_error << "\n";
        return EXIT_CODE_FAILURE;
    }

    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    for (const legacy_archive::BundleSummary& bundle : bundles) {
        out << sanitize_tsv_field(bundle.bundle_id);
        for (const std::string& relative_file : bundle.relative_files) {
            out << '\t' << sanitize_tsv_field(relative_file);
        }
        out << '\n';
    }

    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
