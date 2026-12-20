#include "legacy_restore_command.h"

#include "account_management.h"
#include "legacy_character_archive.h"
#include "rotstool_command.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <ostream>
#include <system_error>
#include <utility>

namespace rotstool {
namespace {

    // Prefix of every error line emitted by rotstool legacy restore.
    constexpr std::string_view MESSAGE_PREFIX = "rotstool legacy restore: ";

    // Parsed CLI arguments for one rotstool legacy restore invocation.
    struct LegacyRestoreOptions {
        // Lib root containing legacy_archive/, accounts/, and legacy directories.
        std::filesystem::path lib;
        // Optional bundle identifier when multiple archived bundles exist.
        std::optional<std::string> bundle_id;
        // Whether to unlink and delete the active account copy after copying originals back.
        bool unlink = false;
        // Character name to restore.
        std::string character_name;
    };

    // Splits "--opt=val" into ("--opt", "val") or returns (arg, nullopt).
    std::pair<std::string_view, std::optional<std::string_view>> split_option(std::string_view argument)
    {
        const std::size_t equals_position = argument.find('=');
        if (equals_position == std::string_view::npos) {
            return { argument, std::nullopt };
        }

        return { argument.substr(0, equals_position), argument.substr(equals_position + 1) };
    }

    // Parses arguments into out_options; returns false with a diagnostic on bad usage.
    bool parse_legacy_restore_options(
        const std::vector<std::string>& arguments, LegacyRestoreOptions& out_options, std::string& out_error_message)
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
            const std::string_view option_name = option.first;
            if (option_name == "--unlink") {
                if (option.second.has_value()) {
                    out_error_message = "--unlink takes no value.";
                    return false;
                }
                out_options.unlink = true;
                continue;
            }

            if (option_name != "--lib" && option_name != "--bundle") {
                out_error_message = "unknown option " + std::string(option_name) + ".";
                return false;
            }

            std::string_view value;
            if (option.second.has_value()) {
                value = *option.second;
            } else if (index + 1 < arguments.size()) {
                ++index;
                value = arguments[index];
            } else {
                out_error_message = std::string(option_name) + " needs a value.";
                return false;
            }

            if (value.empty()) {
                out_error_message = std::string(option_name) + " needs a non-empty value.";
                return false;
            }

            if (option_name == "--lib") {
                if (has_lib) {
                    out_error_message = "--lib may be given only once.";
                    return false;
                }
                out_options.lib = std::filesystem::path(value);
                has_lib = true;
                continue;
            }

            if (out_options.bundle_id.has_value()) {
                out_error_message = "--bundle may be given only once.";
                return false;
            }

            out_options.bundle_id = std::string(value);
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

    // Returns current Unix time in whole seconds.
    long current_time_in_seconds()
    {
        const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
        const std::chrono::system_clock::duration elapsed = now.time_since_epoch();
        const std::chrono::seconds since_epoch
            = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
        return static_cast<long>(since_epoch.count());
    }

    // Picks the bundle ID to restore, failing when none exists or selection is ambiguous.
    bool select_bundle_id(const std::vector<legacy_archive::BundleSummary>& bundles,
        const std::optional<std::string>& requested_bundle_id, std::string& out_selected_id,
        std::string& out_error_message)
    {
        if (bundles.empty()) {
            out_error_message = "no archived legacy bundles found for that character.";
            return false;
        }

        if (requested_bundle_id.has_value()) {
            for (const legacy_archive::BundleSummary& bundle : bundles) {
                if (bundle.bundle_id == *requested_bundle_id) {
                    out_selected_id = bundle.bundle_id;
                    return true;
                }
            }
            out_error_message = "archived bundle '" + *requested_bundle_id + "' was not found.";
            return false;
        }

        if (bundles.size() > 1) {
            out_error_message = "multiple archived bundles exist; pass --bundle <id>. Available:";
            for (const legacy_archive::BundleSummary& bundle : bundles) {
                out_error_message += " " + bundle.bundle_id;
            }
            return false;
        }

        out_selected_id = bundles.front().bundle_id;
        return true;
    }

} // namespace

int run_legacy_restore(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
    LegacyRestoreOptions options;
    std::string error_message;
    if (!parse_legacy_restore_options(arguments, options, error_message)) {
        err << MESSAGE_PREFIX << error_message << "\n"
            << LEGACY_RESTORE_USAGE << "\n";
        return EXIT_CODE_USAGE;
    }

    if (!account::is_valid_character_name(options.character_name, &error_message)) {
        err << MESSAGE_PREFIX << error_message << "\n";
        return EXIT_CODE_FAILURE;
    }

    std::error_code status_error;
    const bool lib_is_directory = std::filesystem::is_directory(options.lib, status_error);
    if (status_error) {
        err << MESSAGE_PREFIX << "--lib directory '" << options.lib.string() << "' could not be inspected: " << status_error.message() << "\n";
        return EXIT_CODE_FAILURE;
    }

    if (!lib_is_directory) {
        err << MESSAGE_PREFIX << "--lib directory '" << options.lib.string() << "' does not exist or is not a directory.\n";
        return EXIT_CODE_FAILURE;
    }

    std::vector<legacy_archive::BundleSummary> bundles;
    if (!legacy_archive::list_bundles(options.lib, options.character_name, bundles, error_message)) {
        err << MESSAGE_PREFIX << error_message << "\n";
        return EXIT_CODE_FAILURE;
    }

    std::string selected_bundle_id;
    if (!select_bundle_id(bundles, options.bundle_id, selected_bundle_id, error_message)) {
        err << MESSAGE_PREFIX << error_message << "\n";
        return EXIT_CODE_FAILURE;
    }

    const std::string lib_string = options.lib.string();
    std::string owner_account;
    if (!account::find_linked_character_owner_account(lib_string, options.character_name, &owner_account, &error_message)) {
        err << MESSAGE_PREFIX << "failed to check account ownership for '"
            << options.character_name << "'.\n";
        return EXIT_CODE_FAILURE;
    }

    if (!owner_account.empty() && !options.unlink) {
        err << MESSAGE_PREFIX
            << "character is currently linked to an account; pass --unlink to unlink the account copy or restore in a separate copy of the lib (including legacy_archive/).\n";
        return EXIT_CODE_FAILURE;
    }

    legacy_archive::RestoreResult restored;
    if (!legacy_archive::restore_bundle(options.lib, options.character_name, selected_bundle_id, restored, error_message)) {
        err << MESSAGE_PREFIX << error_message << "\n";
        return EXIT_CODE_FAILURE;
    }

    if (!error_message.empty()) {
        err << MESSAGE_PREFIX << "warning: " << error_message << "\n";
    }

    bool unlinked = false;
    if (!owner_account.empty()) {
        const long now_seconds = current_time_in_seconds();
        if (!account::admin_delete_linked_character(lib_string, owner_account, options.character_name,
                now_seconds, nullptr, &error_message)) {
            std::string rollback_failures;
            for (auto iterator = restored.restored_files.rbegin(); iterator != restored.restored_files.rend(); ++iterator) {
                std::error_code remove_error;
                std::filesystem::remove(*iterator, remove_error);
                if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                    if (!rollback_failures.empty()) {
                        rollback_failures += "; ";
                    }
                    const std::string path_text = iterator->string();
                    const std::string remove_error_text = remove_error.message();
                    rollback_failures += path_text + ": " + remove_error_text;
                }
            }

            if (rollback_failures.empty()) {
                err << MESSAGE_PREFIX << "failed to unlink account copy for '" << options.character_name
                    << "' (restored files removed).\n";
            } else {
                err << MESSAGE_PREFIX << "failed to unlink account copy; could not remove restored file(s): "
                    << rollback_failures << "\n";
            }
            return EXIT_CODE_FAILURE;
        }
        unlinked = true;
    }

    std::string_view link_status = "kept";
    if (unlinked) {
        link_status = "unlinked";
    }

    out << account::normalize_account_name(options.character_name)
        << '\t' << restored.bundle_id
        << '\t' << link_status
        << '\t' << restored.restored_files.size() << " file(s)\n";
    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
