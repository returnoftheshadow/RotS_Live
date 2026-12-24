#include "legacy_restore_command.h"

#include "account_management.h"
#include "ascii.h"
#include "legacy_character_archive.h"
#include "rotstool_command.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <ostream>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace rotstool {
namespace {

    // Prefix of every error line emitted by rotstool legacy restore.
    constexpr std::string_view MESSAGE_PREFIX = "rotstool legacy restore: ";
    // Standard bucket subdirectories under <lib>/players/. ZZZ holds both non-letter-starting
    // characters and deleted-character archives; scanning it is intentional conservative fail-closed
    // behavior (matching fixture_lib_writer.cpp).
    constexpr std::array<std::string_view, 6> PLAYER_BUCKETS = { "A-E", "F-J", "K-O", "P-T", "U-Z", "ZZZ" };
    // Prefix length of "players/" inside BundleSummary::relative_files entries.
    constexpr std::size_t PLAYERS_PREFIX_LENGTH = 8;
    // Maximum key width parsed from legacy text player lines (matches db.cpp:2535).
    constexpr std::size_t LEGACY_PLAYER_KEY_WIDTH = 12;
    // Added to the name of a live file set aside while --unlink restores over it.
    constexpr std::string_view REPLACED_PENDING_SUFFIX = ".replaced-pending";

    // Parsed CLI arguments for one rotstool legacy restore invocation.
    struct LegacyRestoreOptions {
        // Lib root containing legacy_archive/, accounts/, and legacy directories.
        std::filesystem::path lib;
        // Optional bundle identifier when multiple archived bundles exist.
        std::optional<std::string> bundle_id;
        // Whether to back up and replace the linked account copy, then unlink and delete it.
        bool unlink = false;
        // Character name to restore.
        std::string character_name;
    };

    // Replaces ASCII and C1 control bytes so untrusted paths cannot spoof diagnostics or terminals.
    std::string sanitize_diagnostic_text(std::string_view text)
    {
        std::string result;
        result.reserve(text.size());
        for (const char character : text) {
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

    // Writes a prefixed, control-byte-sanitized diagnostic line to err.
    void emit_error(std::ostream& err, std::string_view message)
    {
        const std::string safe_message = sanitize_diagnostic_text(message);
        err << MESSAGE_PREFIX << safe_message << "\n";
    }

    // Refuses --unlink unless the owner's character JSON exists and its idnum matches one of
    // archived_idnums, preventing deletion of a reused-name character belonging to someone else.
    bool verify_owner_character_matches_archived_idnums(
        const std::string& lib_string, const std::string& owner_account,
        const std::string& character_name, const std::filesystem::path& character_path,
        const std::vector<long>& archived_idnums, std::string& out_error_message)
    {
        if (archived_idnums.empty()) {
            out_error_message = "refusing to unlink: archived bundle has no verified positive idnum to match against the active account character.";
            return false;
        }

        std::error_code status_error;
        const std::filesystem::file_status status = std::filesystem::symlink_status(character_path, status_error);
        if (status_error || status.type() != std::filesystem::file_type::regular) {
            out_error_message = "refusing to unlink: active account character file is missing or not a regular file.";
            return false;
        }

        char_file_u stored { };
        std::string read_error;
        if (!account::read_account_character_file(
                lib_string, owner_account, character_name, &stored, &read_error)) {
            out_error_message = "refusing to unlink: failed to read active account character file.";
            return false;
        }

        const long active_id = stored.specials2.idnum;
        for (const long archived_id : archived_idnums) {
            if (archived_id > 0 && active_id == archived_id) {
                return true;
            }
        }

        out_error_message = "refusing to unlink: active account character idnum ("
            + std::to_string(active_id)
            + ") does not match any idnum in the archived bundle.";
        return false;
    }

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

    // Parses a non-negative base-10 long strictly without overflow or trailing characters.
    bool parse_non_negative_long(std::string_view text, long& out_value)
    {
        if (text.empty()) {
            return false;
        }

        long value = 0;
        const long max_value = std::numeric_limits<long>::max();
        for (const char character : text) {
            if (!ascii::is_digit(character)) {
                return false;
            }

            const long digit = static_cast<long>(character - '0');
            if (value > (max_value - digit) / 10) {
                return false;
            }

            value = value * 10 + digit;
        }

        out_value = value;
        return true;
    }

    // Parses "<base>.<level>.<race>.<idnum>.<log_time>.<flags>", extracting base name and idnum.
    bool parse_versioned_player_filename(
        std::string_view filename, std::string& out_base_name, long& out_idnum)
    {
        const std::size_t first_dot = filename.find('.');
        if (first_dot == std::string_view::npos || first_dot == 0) {
            return false;
        }

        const std::string_view suffix = filename.substr(first_dot + 1);
        std::size_t position = 0;
        std::string_view idnum_field;
        for (int field_index = 0; field_index < 5; ++field_index) {
            const std::size_t field_start = position;
            while (position < suffix.size() && suffix[position] != '.') {
                if (!ascii::is_digit(suffix[position])) {
                    return false;
                }
                ++position;
            }

            if (position == field_start) {
                return false;
            }

            if (field_index == 2) {
                idnum_field = suffix.substr(field_start, position - field_start);
            }

            if (field_index < 4) {
                if (position >= suffix.size() || suffix[position] != '.') {
                    return false;
                }
                ++position;
            }
        }

        if (position != suffix.size()) {
            return false;
        }

        long parsed_idnum = 0;
        if (!parse_non_negative_long(idnum_field, parsed_idnum)) {
            return false;
        }

        const std::string_view base_name_view = filename.substr(0, first_dot);
        out_base_name = std::string(base_name_view);
        out_idnum = parsed_idnum;
        return true;
    }

    // Returns true when character is horizontal ASCII whitespace used in legacy player files.
    bool is_field_space(char character)
    {
        return character == ' ' || character == '\t';
    }

    // Reads the "idnum <n>" line from a legacy text player file (skipping tilde-terminated
    // description blocks and clamping negative integer values to 0 with out_found = true);
    // returns false on I/O or parse failure.
    bool parse_idnum_from_player_file(const std::filesystem::path& path,
        bool& out_found, long& out_idnum, std::string& out_error_message)
    {
        out_found = false;
        out_idnum = 0;
        const std::filesystem::path filename = path.filename();
        const std::string filename_text = filename.string();

        std::ifstream input(path, std::ios::binary);
        if (!input.is_open()) {
            out_error_message = "failed to read player file '" + filename_text + "' for idnum check.";
            return false;
        }

        bool in_description = false;
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            if (in_description) {
                if (line.find('~') != std::string::npos) {
                    in_description = false;
                }
                continue;
            }

            const std::string_view view(line);
            const std::size_t key_limit = std::min(LEGACY_PLAYER_KEY_WIDTH, view.size());
            std::size_t key_end = 0;
            while (key_end < key_limit && !is_field_space(view[key_end])) {
                ++key_end;
            }

            const std::string_view key = view.substr(0, key_end);
            if (key == "description") {
                in_description = true;
                continue;
            }

            if (key == "end") {
                break;
            }

            if (key != "idnum") {
                continue;
            }

            std::size_t value_start = key_end;
            while (value_start < view.size() && is_field_space(view[value_start])) {
                ++value_start;
            }

            std::size_t value_end = value_start;
            while (value_end < view.size() && !is_field_space(view[value_end])) {
                ++value_end;
            }

            const std::string_view value = view.substr(value_start, value_end - value_start);
            if (value.empty()) {
                out_error_message = "failed to parse idnum in player file '" + filename_text + "'.";
                return false;
            }

            if (value.front() == '-') {
                const std::string_view magnitude_text = value.substr(1);
                long ignored_magnitude = 0;
                if (!parse_non_negative_long(magnitude_text, ignored_magnitude)) {
                    out_error_message = "failed to parse idnum in player file '" + filename_text + "'.";
                    return false;
                }

                // Negative idnums are never positive collisions.
                out_found = true;
                out_idnum = 0;
                return true;
            }

            long parsed_idnum = 0;
            if (!parse_non_negative_long(value, parsed_idnum)) {
                out_error_message = "failed to parse idnum in player file '" + filename_text + "'.";
                return false;
            }

            out_found = true;
            out_idnum = parsed_idnum;
            return true;
        }

        if (input.bad()) {
            out_error_message = "failed while reading player file '" + filename_text + "' for idnum check.";
            return false;
        }

        if (in_description) {
            out_error_message = "unterminated description field in player file '" + filename_text + "'.";
            return false;
        }

        return true;
    }

    // Appends idnum to in_out_idnums when positive and not already present.
    void add_unique_positive_idnum(long idnum, std::vector<long>& in_out_idnums)
    {
        if (idnum <= 0) {
            return;
        }

        const auto found = std::find(in_out_idnums.begin(), in_out_idnums.end(), idnum);
        if (found == in_out_idnums.end()) {
            in_out_idnums.push_back(idnum);
        }
    }

    // Collects all distinct positive idnums across the bundle's archived players/ files (checking
    // both versioned filenames and file contents, falling back to bundle.idnum if none found).
    // Fails closed if any archived player file cannot be read or parsed, or is a symlink.
    bool resolve_archived_idnums(const legacy_archive::BundleSummary& bundle,
        std::vector<long>& out_idnums, std::string& out_error_message)
    {
        out_idnums.clear();
        for (const std::string& relative_file : bundle.relative_files) {
            const std::string_view relative_view(relative_file);
            if (relative_view.rfind("players/", 0) != 0) {
                continue;
            }

            const std::string_view encoded_basename = relative_view.substr(PLAYERS_PREFIX_LENGTH);
            const std::string decoded_basename
                = legacy_archive::decode_portable_segment(encoded_basename);
            std::string base_name;
            long versioned_idnum = 0;
            const bool is_versioned
                = parse_versioned_player_filename(decoded_basename, base_name, versioned_idnum);
            if (is_versioned) {
                add_unique_positive_idnum(versioned_idnum, out_idnums);
            }

            const std::filesystem::path archived_player_path = bundle.bundle_dir / relative_file;
            std::error_code status_error;
            const std::filesystem::file_status entry_status
                = std::filesystem::symlink_status(archived_player_path, status_error);
            if (status_error || entry_status.type() != std::filesystem::file_type::regular) {
                out_error_message = "refusing to restore: archived player entry is missing or not a regular file.";
                return false;
            }

            bool found = false;
            long file_idnum = 0;
            if (!parse_idnum_from_player_file(archived_player_path, found, file_idnum, out_error_message)) {
                return false;
            }

            if (found) {
                add_unique_positive_idnum(file_idnum, out_idnums);
            }
        }

        if (out_idnums.empty() && bundle.idnum > 0) {
            out_idnums.push_back(bundle.idnum);
        }

        return true;
    }

    // Checks non-following symlink_status of path, treating ENOENT as file_type::not_found.
    bool inspect_path_no_follow(const std::filesystem::path& path,
        std::filesystem::file_status& out_status, std::string_view label,
        std::string& out_error_message)
    {
        std::error_code error;
        out_status = std::filesystem::symlink_status(path, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            out_error_message = "failed to inspect " + std::string(label) + " for idnum collisions.";
            return false;
        }

        if (error == std::errc::no_such_file_or_directory) {
            out_status = std::filesystem::file_status(std::filesystem::file_type::not_found);
        }

        return true;
    }

    // Verifies that target_path stays under base_dir and traverses no symlink component.
    // Missing trailing components are allowed. Never embeds email paths in out_error_message.
    bool verify_no_symlink_components_under(const std::filesystem::path& base_dir,
        const std::filesystem::path& target_path, std::string& out_error_message)
    {
        const std::filesystem::path normalized_base = base_dir.lexically_normal();
        const std::filesystem::path normalized_target = target_path.lexically_normal();
        const std::filesystem::path relative = normalized_target.lexically_relative(normalized_base);
        if (relative.empty() || relative.is_absolute()) {
            out_error_message = "refusing to inspect account path outside accounts directory.";
            return false;
        }

        const auto first_part = relative.begin();
        if (first_part != relative.end() && *first_part == "..") {
            out_error_message = "refusing to inspect account path outside accounts directory.";
            return false;
        }

        std::filesystem::path current = normalized_base;
        for (const std::filesystem::path& component : relative) {
            current /= component;
            std::error_code status_error;
            const std::filesystem::file_status status
                = std::filesystem::symlink_status(current, status_error);
            if (status_error == std::errc::no_such_file_or_directory) {
                return true;
            }

            if (status_error) {
                out_error_message = "failed to inspect account storage path for symlinks.";
                return false;
            }

            if (status.type() == std::filesystem::file_type::not_found) {
                return true;
            }

            if (status.type() == std::filesystem::file_type::symlink) {
                out_error_message = "refusing to restore: symlink encountered inside accounts directory.";
                return false;
            }
        }

        return true;
    }

    // Refuses restore if another account-native character holds any idnum in target_idnums.
    // Fails closed on unreadable accounts, symlinks, or character records without exposing emails.
    bool check_account_idnum_collision(const std::filesystem::path& lib,
        const std::string& lib_string, std::string_view normalized_target_name,
        const std::vector<long>& target_idnums, std::string& out_error_message)
    {
        if (target_idnums.empty()) {
            return true;
        }

        const std::filesystem::path accounts_dir = lib / "accounts";
        std::filesystem::file_status accounts_status;
        if (!inspect_path_no_follow(accounts_dir, accounts_status, "accounts directory", out_error_message)) {
            return false;
        }

        if (accounts_status.type() == std::filesystem::file_type::not_found) {
            return true;
        }

        if (accounts_status.type() != std::filesystem::file_type::directory) {
            out_error_message = "accounts path is not a regular directory.";
            return false;
        }

        // Pre-scan top-level account bucket entries so symlinked buckets are rejected before
        // for_each_account_record_on_disk() follows them with stat() or skips empty ones.
        std::error_code bucket_iter_error;
        const std::filesystem::directory_iterator bucket_end;
        std::filesystem::directory_iterator bucket_iterator(accounts_dir, bucket_iter_error);
        if (bucket_iter_error) {
            out_error_message = "failed to scan accounts directory for symlinks.";
            return false;
        }

        while (bucket_iterator != bucket_end) {
            const std::filesystem::path bucket_entry = bucket_iterator->path();
            std::filesystem::file_status bucket_entry_status;
            if (!inspect_path_no_follow(bucket_entry, bucket_entry_status, "accounts bucket", out_error_message)) {
                return false;
            }

            if (bucket_entry_status.type() == std::filesystem::file_type::symlink) {
                out_error_message = "refusing to restore: symlink encountered inside accounts directory.";
                return false;
            }

            bucket_iterator.increment(bucket_iter_error);
            if (bucket_iter_error) {
                out_error_message = "failed while scanning accounts directory for symlinks.";
                return false;
            }
        }

        bool failed = false;
        std::string failure_message;
        std::string walk_error;
        const bool walked = account::for_each_account_record_on_disk(
            lib_string,
            [&](const account::AccountRecordOnDisk& record) -> void {
                if (failed) {
                    return;
                }

                if (!record.unreadable_bucket && !record.record_path.empty()) {
                    const std::filesystem::path record_path(record.record_path);
                    if (!verify_no_symlink_components_under(accounts_dir, record_path, failure_message)) {
                        failed = true;
                        return;
                    }
                }

                if (!record.parsed || record.unreadable_bucket) {
                    failed = true;
                    failure_message = "failed to scan account storage for idnum collisions (unreadable account record or bucket).";
                    return;
                }

                const std::filesystem::path record_path(record.record_path);
                const std::filesystem::path account_dir = record_path.parent_path();
                std::unordered_set<std::string> checked_names;
                const auto check_character = [&](const std::string& raw_name) -> void {
                    if (failed) {
                        return;
                    }

                    const std::string normalized_other = account::normalize_account_name(raw_name);
                    if (normalized_other.empty() || normalized_other == normalized_target_name) {
                        return;
                    }

                    const auto [inserted_iterator, inserted] = checked_names.insert(normalized_other);
                    if (!inserted) {
                        return;
                    }

                    const std::string normalized_email = account::normalize_email(record.account.normalized_email);
                    if (!normalized_email.empty()) {
                        const std::string email_account_file = account::account_file_path(lib_string, normalized_email);
                        const std::filesystem::path email_account_path(email_account_file);
                        const std::filesystem::path email_account_dir = email_account_path.parent_path();
                        const std::string character_filename = normalized_other + ".character.json";
                        const std::filesystem::path character_path = email_account_dir / character_filename;
                        if (!verify_no_symlink_components_under(accounts_dir, character_path, failure_message)) {
                            failed = true;
                            return;
                        }
                    }

                    if (record.directory_layout) {
                        const std::string character_filename = normalized_other + ".character.json";
                        const std::filesystem::path character_path = account_dir / character_filename;
                        if (!verify_no_symlink_components_under(accounts_dir, character_path, failure_message)) {
                            failed = true;
                            return;
                        }
                    }

                    bool exists = false;
                    std::string char_error;
                    if (!account::inspect_account_character_file_from_record(
                            lib_string, record.account, normalized_other, &exists, &char_error)) {
                        failed = true;
                        failure_message = "failed to inspect an account-native character while checking idnum collisions.";
                        return;
                    }

                    if (!exists) {
                        return;
                    }

                    char_file_u stored { };
                    if (!account::read_account_character_file_from_record(
                            lib_string, record.account, normalized_other, &stored, &char_error)) {
                        failed = true;
                        failure_message = "failed to read an account-native character while checking idnum collisions.";
                        return;
                    }

                    const auto hit = std::find(
                        target_idnums.begin(), target_idnums.end(), stored.specials2.idnum);
                    if (hit != target_idnums.end()) {
                        failed = true;
                        const std::string idnum_text = std::to_string(stored.specials2.idnum);
                        failure_message = "refusing to restore: idnum " + idnum_text
                            + " is already in use by account-native character '" + normalized_other + "'.";
                    }
                };

                for (const std::string& character : record.account.characters) {
                    check_character(character);
                }

                for (const account::AccountData::CharacterLinkReference& link : record.account.character_links) {
                    check_character(link.character_name);
                }
            },
            &walk_error);

        if (!walked) {
            out_error_message = "failed to scan accounts directory for idnum collisions.";
            return false;
        }

        if (failed) {
            out_error_message = std::move(failure_message);
            return false;
        }

        return true;
    }

    // Refuses restore if another live legacy player file under <lib>/players/ holds any idnum in
    // target_idnums. Fails closed on unreadable buckets, symlinks, or unreadable player files.
    bool check_live_legacy_idnum_collision(const std::filesystem::path& lib,
        std::string_view normalized_target_name, const std::vector<long>& target_idnums,
        std::string& out_error_message)
    {
        if (target_idnums.empty()) {
            return true;
        }

        const std::filesystem::path players_dir = lib / "players";
        std::filesystem::file_status players_status;
        if (!inspect_path_no_follow(players_dir, players_status, "players directory", out_error_message)) {
            return false;
        }

        if (players_status.type() == std::filesystem::file_type::not_found) {
            return true;
        }

        if (players_status.type() != std::filesystem::file_type::directory) {
            out_error_message = "players path is not a regular directory.";
            return false;
        }

        for (const std::string_view bucket : PLAYER_BUCKETS) {
            const std::filesystem::path bucket_dir = players_dir / bucket;
            std::filesystem::file_status bucket_status;
            if (!inspect_path_no_follow(bucket_dir, bucket_status, "players bucket directory", out_error_message)) {
                return false;
            }

            if (bucket_status.type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (bucket_status.type() != std::filesystem::file_type::directory) {
                out_error_message = "players bucket '" + std::string(bucket) + "' is not a regular directory.";
                return false;
            }

            std::error_code iter_error;
            const std::filesystem::directory_iterator end_iterator;
            std::filesystem::directory_iterator iterator(bucket_dir, iter_error);
            if (iter_error) {
                out_error_message = "failed to scan players bucket '" + std::string(bucket) + "' for idnum collisions.";
                return false;
            }

            while (iterator != end_iterator) {
                const std::filesystem::path entry_path = iterator->path();
                const std::filesystem::path entry_filename = entry_path.filename();
                const std::string entry_name = entry_filename.string();
                if (!entry_name.empty() && entry_name.front() != '.') {
                    std::filesystem::file_status entry_status;
                    if (!inspect_path_no_follow(entry_path, entry_status, "live player entry", out_error_message)) {
                        return false;
                    }

                    if (entry_status.type() == std::filesystem::file_type::symlink) {
                        out_error_message = "refusing to restore: symlink encountered in players bucket '"
                            + std::string(bucket) + "'.";
                        return false;
                    }

                    if (entry_status.type() == std::filesystem::file_type::regular) {
                        std::string base_name;
                        long entry_idnum = 0;
                        bool has_idnum = false;
                        if (parse_versioned_player_filename(entry_name, base_name, entry_idnum)) {
                            has_idnum = true;
                        } else {
                            base_name = entry_name;
                        }

                        const std::string normalized_other = ascii::to_lower_copy(base_name);
                        if (normalized_other != normalized_target_name) {
                            if (!has_idnum) {
                                if (!parse_idnum_from_player_file(entry_path, has_idnum, entry_idnum, out_error_message)) {
                                    return false;
                                }
                            }

                            if (has_idnum) {
                                const auto hit = std::find(
                                    target_idnums.begin(), target_idnums.end(), entry_idnum);
                                if (hit != target_idnums.end()) {
                                    const std::string idnum_text = std::to_string(entry_idnum);
                                    out_error_message = "refusing to restore: idnum " + idnum_text
                                        + " is already in use by live legacy character '" + normalized_other + "'.";
                                    return false;
                                }
                            }
                        }
                    }
                }

                iterator.increment(iter_error);
                if (iter_error) {
                    out_error_message = "failed while scanning players bucket '" + std::string(bucket) + "' for idnum collisions.";
                    return false;
                }
            }
        }

        return true;
    }

    // Removes restored live legacy files in reverse order, writing any errors to out_failures.
    void rollback_restored_files(
        const std::vector<std::filesystem::path>& restored_files, std::string& out_failures)
    {
        out_failures.clear();
        for (auto iterator = restored_files.rbegin(); iterator != restored_files.rend(); ++iterator) {
            std::error_code remove_error;
            std::filesystem::remove(*iterator, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                if (!out_failures.empty()) {
                    out_failures += "; ";
                }
                const std::string path_text = iterator->string();
                const std::string remove_error_text = remove_error.message();
                out_failures += path_text + ": " + remove_error_text;
            }
        }
    }

    // Lists the character's existing plrobjs/ and exploits/ files, which belong to the account copy
    // while it is linked: every object save writes plrobjs/<name>.obj before objects.json.
    bool collect_linked_runtime_files(const std::filesystem::path& lib, const std::string& character_name,
        std::vector<std::filesystem::path>& out_files, std::string& out_error_message)
    {
        out_files.clear();
        const std::string lib_string = lib.string();
        const std::array<std::filesystem::path, 2> candidates = {
            account::legacy_object_file_path(lib_string, character_name),
            account::legacy_exploits_file_path(lib_string, character_name)
        };
        for (const std::filesystem::path& candidate : candidates) {
            const std::string candidate_text = candidate.string();
            std::string symlink_error;
            if (!verify_no_symlink_components_under(lib, candidate, symlink_error)) {
                out_error_message = "refusing to restore: '" + candidate_text
                    + "' is a symlink, is under one, or could not be inspected.";
                return false;
            }

            std::filesystem::file_status status;
            if (!inspect_path_no_follow(candidate, status, "live legacy file", out_error_message)) {
                return false;
            }

            if (status.type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (status.type() != std::filesystem::file_type::regular) {
                out_error_message = "refusing to restore: '" + candidate_text + "' is not a regular file.";
                return false;
            }

            out_files.push_back(candidate);
        }

        return true;
    }

    // Returns where set_files_aside() moves file, in the same folder.
    std::filesystem::path pending_path_for(const std::filesystem::path& file)
    {
        std::filesystem::path pending = file;
        pending += REPLACED_PENDING_SUFFIX;
        return pending;
    }

    // Renames each file to its pending path, recording it in out_set_aside. Stops at the first
    // failure, or at a pending file an interrupted run left.
    bool set_files_aside(const std::vector<std::filesystem::path>& files,
        std::vector<std::filesystem::path>& out_set_aside, std::string& out_error_message)
    {
        out_set_aside.clear();
        for (const std::filesystem::path& file : files) {
            const std::filesystem::path pending = pending_path_for(file);
            const std::string pending_text = pending.string();
            std::error_code status_error;
            const std::filesystem::file_status status = std::filesystem::symlink_status(pending, status_error);
            if (status.type() != std::filesystem::file_type::not_found) {
                out_error_message = "refusing to restore: '" + pending_text
                    + "' exists or could not be inspected; an interrupted restore may have left it.";
                return false;
            }

            std::error_code rename_error;
            std::filesystem::rename(file, pending, rename_error);
            if (rename_error) {
                const std::string rename_error_text = rename_error.message();
                out_error_message = "failed to set aside a live file as '" + pending_text + "': " + rename_error_text;
                return false;
            }

            out_set_aside.push_back(file);
        }

        return true;
    }

    // Renames every set-aside file back, never over an existing file. Returns text naming each
    // file still at its pending path; empty when all are back.
    std::string put_files_back(const std::vector<std::filesystem::path>& set_aside)
    {
        std::string failures;
        for (const std::filesystem::path& file : set_aside) {
            const std::filesystem::path pending = pending_path_for(file);
            std::error_code status_error;
            const std::filesystem::file_status status = std::filesystem::symlink_status(file, status_error);
            std::error_code rename_error;
            if (status.type() == std::filesystem::file_type::not_found) {
                std::filesystem::rename(pending, file, rename_error);
                if (!rename_error) {
                    continue;
                }
            }

            const std::string pending_text = pending.string();
            failures += " (live file left at '" + pending_text + "')";
        }

        return failures;
    }

    // Undoes the --unlink preparation after a refused restore: puts the set-aside files back, then
    // discards the backup, which is kept if any file is not back. Returns text to append to the
    // error; empty when everything was undone.
    std::string undo_account_backup(legacy_archive::AccountBackupResult& in_out_backup,
        const std::vector<std::filesystem::path>& set_aside)
    {
        const std::string backup_id = in_out_backup.backup_id;
        const std::string failures = put_files_back(set_aside);
        if (!failures.empty()) {
            return failures + " (account backup retained as '" + backup_id + "')";
        }

        std::string discard_error;
        if (!legacy_archive::discard_account_backup(in_out_backup, discard_error)) {
            return " (could not remove account backup '" + backup_id + "': " + discard_error + ")";
        }

        return "";
    }

    // Picks the bundle to restore, failing when none exists or selection is ambiguous.
    bool select_bundle(const std::vector<legacy_archive::BundleSummary>& bundles,
        const std::optional<std::string>& requested_bundle_id,
        const legacy_archive::BundleSummary*& out_selected, std::string& out_error_message)
    {
        out_selected = nullptr;
        if (bundles.empty()) {
            out_error_message = "no archived legacy bundles found for that character.";
            return false;
        }

        if (requested_bundle_id.has_value()) {
            for (const legacy_archive::BundleSummary& bundle : bundles) {
                if (bundle.bundle_id == *requested_bundle_id) {
                    out_selected = &bundle;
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

        out_selected = &bundles.front();
        return true;
    }

} // namespace

int run_legacy_restore(const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
    LegacyRestoreOptions options;
    std::string error_message;
    if (!parse_legacy_restore_options(arguments, options, error_message)) {
        emit_error(err, error_message);
        err << LEGACY_RESTORE_USAGE << "\n";
        return EXIT_CODE_USAGE;
    }

    if (!account::is_valid_character_name(options.character_name, &error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    std::error_code status_error;
    const bool lib_is_directory = std::filesystem::is_directory(options.lib, status_error);
    if (status_error) {
        const std::string lib_text = options.lib.string();
        const std::string status_text = status_error.message();
        emit_error(err, "--lib directory '" + lib_text + "' could not be inspected: " + status_text);
        return EXIT_CODE_FAILURE;
    }

    if (!lib_is_directory) {
        const std::string lib_text = options.lib.string();
        emit_error(err, "--lib directory '" + lib_text + "' does not exist or is not a directory.");
        return EXIT_CODE_FAILURE;
    }

    std::vector<legacy_archive::BundleSummary> bundles;
    if (!legacy_archive::list_bundles(options.lib, options.character_name, bundles, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const legacy_archive::BundleSummary* selected_bundle = nullptr;
    if (!select_bundle(bundles, options.bundle_id, selected_bundle, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }
    const std::string selected_bundle_id = selected_bundle->bundle_id;

    const std::string lib_string = options.lib.string();
    const std::string normalized_character_name = account::normalize_account_name(options.character_name);
    std::string owner_account;
    if (!account::find_linked_character_owner_account(lib_string, options.character_name, &owner_account, &error_message)) {
        emit_error(err, "failed to check account ownership for '" + options.character_name + "'.");
        return EXIT_CODE_FAILURE;
    }

    std::vector<long> archived_idnums;
    if (!resolve_archived_idnums(*selected_bundle, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    if (!check_account_idnum_collision(options.lib, lib_string, normalized_character_name, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    if (!check_live_legacy_idnum_collision(options.lib, normalized_character_name, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    if (!owner_account.empty() && !options.unlink) {
        emit_error(err, "character is currently linked to an account; pass --unlink to back up the account-native JSON files and any plrobjs/ and exploits/ files its saves left under <dir>/legacy_archive/ and delete the account copy, or restore in a separate copy of the lib (including legacy_archive/).");
        return EXIT_CODE_FAILURE;
    }

    if (owner_account.empty() && options.unlink) {
        emit_error(err, "--unlink was given, but character '" + options.character_name
                + "' is not linked to any account; omit --unlink to restore as unlinked.");
        return EXIT_CODE_FAILURE;
    }

    std::vector<std::filesystem::path> account_files_to_backup;
    if (!owner_account.empty()) {
        std::vector<std::string> resolved_paths;
        std::string resolve_error;
        if (!account::resolve_account_character_asset_paths(
                lib_string, owner_account, options.character_name, &resolved_paths, &resolve_error)) {
            emit_error(err, "failed to validate account-native asset paths for '" + options.character_name + "'.");
            return EXIT_CODE_FAILURE;
        }

        const std::filesystem::path accounts_dir = options.lib / "accounts";
        account_files_to_backup.reserve(resolved_paths.size());
        for (const std::string& resolved_path : resolved_paths) {
            const std::filesystem::path asset_path(resolved_path);
            if (!verify_no_symlink_components_under(accounts_dir, asset_path, error_message)) {
                emit_error(err, error_message);
                return EXIT_CODE_FAILURE;
            }
            account_files_to_backup.push_back(asset_path);
        }

        if (account_files_to_backup.empty()) {
            emit_error(err, "refusing to unlink: active account character asset list is empty.");
            return EXIT_CODE_FAILURE;
        }

        if (!verify_owner_character_matches_archived_idnums(
                lib_string, owner_account, options.character_name,
                account_files_to_backup[0], archived_idnums, error_message)) {
            emit_error(err, error_message);
            return EXIT_CODE_FAILURE;
        }
    }

    // Runtime files are backed up and set aside first: restore_bundle refuses to overwrite live
    // files, and an object file can hold a save that never reached objects.json.
    legacy_archive::AccountBackupResult backup_result;
    std::vector<std::filesystem::path> set_aside;
    if (!owner_account.empty()) {
        std::vector<std::filesystem::path> runtime_files;
        if (!collect_linked_runtime_files(options.lib, options.character_name, runtime_files, error_message)) {
            emit_error(err, error_message);
            return EXIT_CODE_FAILURE;
        }

        account_files_to_backup.insert(account_files_to_backup.end(), runtime_files.begin(), runtime_files.end());
        const long backup_time = current_time_in_seconds();
        long backup_idnum = 0;
        if (!archived_idnums.empty()) {
            backup_idnum = archived_idnums.front();
        }

        std::string backup_error;
        if (!legacy_archive::backup_replaced_account_files(options.lib, options.character_name,
                backup_time, backup_idnum, account_files_to_backup, backup_result, backup_error)) {
            emit_error(err, "failed to back up the account copy of '" + options.character_name
                    + "' under <dir>/legacy_archive/ (nothing was changed): " + backup_error);
            return EXIT_CODE_FAILURE;
        }

        if (!backup_error.empty()) {
            emit_error(err, "warning: account backup '" + backup_result.backup_id
                    + "' completed with metadata warning.");
        }

        if (!set_files_aside(runtime_files, set_aside, error_message)) {
            const std::string undo_note = undo_account_backup(backup_result, set_aside);
            emit_error(err, error_message + undo_note);
            return EXIT_CODE_FAILURE;
        }
    }

    legacy_archive::RestoreResult restored;
    if (!legacy_archive::restore_bundle(options.lib, options.character_name, selected_bundle_id, restored, error_message)) {
        std::string undo_note;
        if (!owner_account.empty()) {
            undo_note = undo_account_backup(backup_result, set_aside);
        }

        emit_error(err, error_message + undo_note);
        return EXIT_CODE_FAILURE;
    }

    if (!error_message.empty()) {
        emit_error(err, "warning: " + error_message);
    }

    bool unlinked = false;
    if (!owner_account.empty()) {
        const long now_seconds = current_time_in_seconds();
        if (!account::admin_delete_linked_character(lib_string, owner_account, options.character_name,
                now_seconds, nullptr, &error_message)) {
            std::string rollback_failures;
            rollback_restored_files(restored.restored_files, rollback_failures);
            std::string backup_note;
            if (!backup_result.backup_id.empty()) {
                backup_note = " (account backup retained as '" + backup_result.backup_id + "')";
            }

            backup_note += put_files_back(set_aside);
            if (rollback_failures.empty()) {
                emit_error(err, "failed to unlink account copy for '" + options.character_name
                        + "' (restored files removed)" + backup_note + ".");
            } else {
                emit_error(err, "failed to unlink account copy" + backup_note
                        + "; could not remove restored file(s): " + rollback_failures);
            }
            return EXIT_CODE_FAILURE;
        }
        unlinked = true;

        for (const std::filesystem::path& file : set_aside) {
            const std::filesystem::path pending = pending_path_for(file);
            std::error_code remove_error;
            std::filesystem::remove(pending, remove_error);
            if (remove_error) {
                const std::string pending_text = pending.string();
                emit_error(err, "warning: could not remove '" + pending_text + "', which is already backed up.");
            }
        }
    }

    std::string_view link_status = "kept";
    if (unlinked) {
        link_status = "unlinked";
    }

    out << normalized_character_name
        << '\t' << restored.bundle_id
        << '\t' << link_status
        << '\t' << restored.restored_files.size() << " file(s)";
    if (!backup_result.backup_id.empty()) {
        out << "\tbackup=" << backup_result.backup_id;
    }
    out << '\n';
    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
