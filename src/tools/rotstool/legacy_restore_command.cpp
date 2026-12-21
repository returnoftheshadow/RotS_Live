#include "legacy_restore_command.h"

#include "rots/account_domain/identity_rules.h"
#include "rots/legacy_archive/legacy_character_archive.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/text_formatting/ascii.h"
#include "rotstool_command.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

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
    // Account JSON filename inside directory-layout account folders.
    constexpr std::string_view ACCOUNT_JSON_NAME = "account.json";
    // JSON extension identifying flat legacy account files.
    constexpr std::string_view JSON_EXTENSION = ".json";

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

    // One parsed account record on disk under <lib>/accounts/.
    struct ScannedAccount {
        // Full path to account.json or legacy flat <account>.json.
        std::filesystem::path account_file;
        // Directory holding character JSON assets for this account.
        std::filesystem::path asset_dir;
        // Decoded account record preserving raw JSON for byte-preserving edits.
        rots::persistence_dto::AccountRecord record;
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
            } else {
                if (out_options.bundle_id.has_value()) {
                    out_error_message = "--bundle may be given only once.";
                    return false;
                }
                out_options.bundle_id = std::string(value);
            }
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

    // Returns current wall-clock Unix time in seconds via standard chrono.
    std::int64_t current_time_in_seconds()
    {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now);
        return static_cast<std::int64_t>(seconds.count());
    }

    // Parses a positive base-10 long strictly without locale or whitespace handling.
    bool parse_positive_long(std::string_view text, long& out_value)
    {
        if (text.empty()) {
            return false;
        }

        unsigned long long accumulator = 0;
        const unsigned long long max_value = static_cast<unsigned long long>(std::numeric_limits<long>::max());
        for (const char character : text) {
            if (!ascii::is_digit(character)) {
                return false;
            }

            const unsigned long long digit = static_cast<unsigned long long>(character - '0');
            if (accumulator > (max_value - digit) / 10) {
                return false;
            }
            accumulator = accumulator * 10 + digit;
        }

        if (accumulator == 0) {
            return false;
        }

        out_value = static_cast<long>(accumulator);
        return true;
    }

    // Parses a versioned legacy player filename "<name>.<level>.<race>.<idnum>.<logtime>.<flags>".
    bool parse_versioned_player_filename(
        std::string_view filename, std::string& out_base_name, long& out_idnum)
    {
        const std::size_t first_dot = filename.find('.');
        if (first_dot == std::string_view::npos || first_dot == 0) {
            return false;
        }

        const std::string_view base_view = filename.substr(0, first_dot);
        out_base_name = std::string(base_view);
        std::string_view rest = filename.substr(first_dot + 1);
        std::array<std::string_view, 5> numeric_parts { };
        for (std::size_t index = 0; index < numeric_parts.size(); ++index) {
            const std::size_t dot_position = rest.find('.');
            const bool is_last = (index + 1 == numeric_parts.size());
            if (is_last != (dot_position == std::string_view::npos)) {
                return false;
            }

            std::string_view part;
            if (is_last) {
                part = rest;
            } else {
                part = rest.substr(0, dot_position);
            }

            if (part.empty()) {
                return false;
            }

            for (std::size_t position = 0; position < part.size(); ++position) {
                const char character = part[position];
                if (!ascii::is_digit(character)) {
                    return false;
                }
            }

            numeric_parts[index] = part;
            if (!is_last) {
                rest.remove_prefix(dot_position + 1);
            }
        }

        long parsed_idnum = 0;
        if (parse_positive_long(numeric_parts[2], parsed_idnum)) {
            out_idnum = parsed_idnum;
        } else {
            out_idnum = 0;
        }
        return true;
    }

    // Reads a single regular file into out_bytes without exception propagation.
    bool read_file_bytes(const std::filesystem::path& file_path, std::string& out_bytes)
    {
        std::ifstream input(file_path, std::ios::binary);
        if (!input.is_open()) {
            return false;
        }

        out_bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        return !input.bad();
    }

    // Parses a signed base-10 long from the start of text, skipping leading spaces/tabs.
    bool parse_signed_long(std::string_view text, long& out_value)
    {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }

        if (text.empty()) {
            return false;
        }

        bool negative = false;
        if (text.front() == '-' || text.front() == '+') {
            negative = (text.front() == '-');
            text.remove_prefix(1);
        }

        if (text.empty() || !ascii::is_digit(text.front())) {
            return false;
        }

        unsigned long long accumulator = 0;
        const unsigned long long max_positive = static_cast<unsigned long long>(std::numeric_limits<long>::max());
        unsigned long long limit = max_positive;
        if (negative) {
            limit = max_positive + 1ULL;
        }

        while (!text.empty() && ascii::is_digit(text.front())) {
            const unsigned long long digit = static_cast<unsigned long long>(text.front() - '0');
            if (accumulator > (limit - digit) / 10) {
                return false;
            }
            accumulator = accumulator * 10 + digit;
            text.remove_prefix(1);
        }

        if (negative) {
            if (accumulator == max_positive + 1ULL) {
                out_value = std::numeric_limits<long>::min();
            } else {
                out_value = -static_cast<long>(accumulator);
            }
        } else {
            out_value = static_cast<long>(accumulator);
        }
        return true;
    }

    // Extracts the character's idnum from a legacy text player file (first "idnum" line).
    // Fails closed if the file cannot be opened, read, or has a malformed idnum value.
    bool parse_idnum_from_player_file(const std::filesystem::path& file_path,
        bool& out_found, long& out_idnum, std::string& out_error_message)
    {
        out_found = false;
        out_idnum = 0;

        std::ifstream input(file_path, std::ios::binary);
        if (!input.is_open()) {
            out_error_message = "failed to open player file while checking idnum collisions.";
            return false;
        }

        std::string line;
        bool in_tilde_string = false;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            // Skip multiline ~-terminated fields (e.g., description) so embedded "end" or
            // padded "idnum       1" lines cannot mask or spoof the real idnum record.
            if (in_tilde_string) {
                if (line.find('~') != std::string::npos) {
                    in_tilde_string = false;
                }
                continue;
            }

            if (line == "end") {
                return true;
            }

            if (line == "description") {
                in_tilde_string = true;
                continue;
            }

            if (line.size() < LEGACY_PLAYER_KEY_WIDTH) {
                continue;
            }

            const std::string_view key_field(line.data(), LEGACY_PLAYER_KEY_WIDTH);
            const std::size_t key_end = key_field.find_first_of(" \t");
            std::string_view key = key_field;
            if (key_end != std::string_view::npos) {
                key = key_field.substr(0, key_end);
            }

            const std::string_view value_field(line.data() + LEGACY_PLAYER_KEY_WIDTH,
                line.size() - LEGACY_PLAYER_KEY_WIDTH);
            if (key == "description") {
                if (value_field.find('~') == std::string_view::npos) {
                    in_tilde_string = true;
                }
                continue;
            }

            if (key != "idnum") {
                continue;
            }

            long parsed_idnum = 0;
            if (!parse_signed_long(value_field, parsed_idnum)) {
                out_error_message = "failed to parse idnum from player file while checking idnum collisions.";
                return false;
            }

            out_found = true;
            out_idnum = parsed_idnum;
            return true;
        }

        if (input.bad()) {
            out_error_message = "failed to read player file while checking idnum collisions.";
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

        if (std::find(in_out_idnums.begin(), in_out_idnums.end(), idnum) == in_out_idnums.end()) {
            in_out_idnums.push_back(idnum);
        }
    }

    // Collects all positive idnums represented by the archived bundle's player files and bundle ID.
    bool resolve_archived_idnums(const legacy_archive::BundleSummary& bundle,
        std::vector<long>& out_idnums, std::string& out_error_message)
    {
        out_idnums.clear();
        for (const std::string& relative_file : bundle.relative_files) {
            if (relative_file.rfind("players/", 0) != 0) {
                continue;
            }

            const std::string_view encoded_basename(relative_file.data() + PLAYERS_PREFIX_LENGTH,
                relative_file.size() - PLAYERS_PREFIX_LENGTH);
            const std::string decoded_basename
                = legacy_archive::decode_portable_segment(encoded_basename);
            std::string base_name;
            long versioned_idnum = 0;
            if (parse_versioned_player_filename(decoded_basename, base_name, versioned_idnum)) {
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

    // Returns the account bucket directory matching account_management_storage.cpp.
    std::string bucket_for_name(std::string_view name)
    {
        const std::string normalized = rots::account_domain::normalize_identity(name);
        if (normalized.empty()) {
            return "ZZZ";
        }

        const char first = normalized.front();
        if (first >= 'a' && first <= 'e') {
            return "A-E";
        }

        if (first >= 'f' && first <= 'j') {
            return "F-J";
        }

        if (first >= 'k' && first <= 'o') {
            return "K-O";
        }

        if (first >= 'p' && first <= 't') {
            return "P-T";
        }

        if (first >= 'u' && first <= 'z') {
            return "U-Z";
        }
        return "ZZZ";
    }

    // Returns true when relative_path is a safe relative path whose final segment equals basename.
    bool is_safe_asset_relative_path(std::string_view relative_path, std::string_view basename)
    {
        std::string_view remaining = relative_path;
        while (true) {
            const std::size_t slash = remaining.find('/');
            if (slash == std::string_view::npos) {
                return remaining == basename;
            }

            const std::string_view segment = remaining.substr(0, slash);
            if (segment.empty() || segment == "." || segment == ".."
                || segment.find_first_of("\\:") != std::string_view::npos) {
                return false;
            }
            remaining.remove_prefix(slash + 1);
        }
    }

    // Scans <lib>/accounts/ without following symlinks and decodes every account.json and flat
    // <name>.json record. Fails closed on symlinks, unreadable buckets, or corrupt JSON.
    bool scan_accounts_on_disk(const std::filesystem::path& lib,
        std::vector<ScannedAccount>& out_accounts, std::string& out_error_message)
    {
        out_accounts.clear();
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

        std::error_code bucket_iter_error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator bucket_iterator(accounts_dir, bucket_iter_error);
        if (bucket_iter_error) {
            out_error_message = "failed to scan accounts directory.";
            return false;
        }

        while (bucket_iterator != end_iterator) {
            const std::filesystem::path bucket_path = bucket_iterator->path();
            const std::filesystem::path bucket_filename = bucket_path.filename();
            const std::string bucket_name = bucket_filename.string();
            if (!bucket_name.empty() && bucket_name.front() == '.') {
                bucket_iterator.increment(bucket_iter_error);
                if (bucket_iter_error) {
                    out_error_message = "failed while scanning accounts directory.";
                    return false;
                }
                continue;
            }

            std::filesystem::file_status bucket_status;
            if (!inspect_path_no_follow(bucket_path, bucket_status, "accounts bucket", out_error_message)) {
                return false;
            }

            if (bucket_status.type() == std::filesystem::file_type::symlink) {
                out_error_message = "refusing to restore: symlink encountered inside accounts directory.";
                return false;
            }

            if (bucket_status.type() != std::filesystem::file_type::directory) {
                bucket_iterator.increment(bucket_iter_error);
                if (bucket_iter_error) {
                    out_error_message = "failed while scanning accounts directory.";
                    return false;
                }
                continue;
            }

            std::error_code entry_iter_error;
            std::filesystem::directory_iterator entry_iterator(bucket_path, entry_iter_error);
            if (entry_iter_error) {
                out_error_message = "failed to scan account bucket directory.";
                return false;
            }

            while (entry_iterator != end_iterator) {
                const std::filesystem::path entry_path = entry_iterator->path();
                const std::filesystem::path entry_filename = entry_path.filename();
                const std::string entry_name = entry_filename.string();
                if (!entry_name.empty() && entry_name.front() == '.') {
                    entry_iterator.increment(entry_iter_error);
                    if (entry_iter_error) {
                        out_error_message = "failed while scanning account bucket directory.";
                        return false;
                    }
                    continue;
                }

                std::filesystem::file_status entry_status;
                if (!inspect_path_no_follow(entry_path, entry_status, "account entry", out_error_message)) {
                    return false;
                }

                if (entry_status.type() == std::filesystem::file_type::symlink) {
                    out_error_message = "refusing to restore: symlink encountered inside accounts directory.";
                    return false;
                }

                std::filesystem::path account_file;
                bool is_candidate = false;
                if (entry_status.type() == std::filesystem::file_type::directory) {
                    const std::filesystem::path candidate = entry_path / ACCOUNT_JSON_NAME;
                    std::filesystem::file_status candidate_status;
                    if (!inspect_path_no_follow(candidate, candidate_status, "account record", out_error_message)) {
                        return false;
                    }

                    if (candidate_status.type() == std::filesystem::file_type::symlink) {
                        out_error_message = "refusing to restore: symlink encountered inside accounts directory.";
                        return false;
                    }

                    if (candidate_status.type() == std::filesystem::file_type::regular) {
                        account_file = candidate;
                        is_candidate = true;
                    } else if (candidate_status.type() != std::filesystem::file_type::not_found) {
                        out_error_message = "failed to inspect account record: unexpected entry type.";
                        return false;
                    }
                } else if (entry_status.type() == std::filesystem::file_type::regular
                    && entry_name.size() > JSON_EXTENSION.size()
                    && entry_name.compare(entry_name.size() - JSON_EXTENSION.size(),
                           JSON_EXTENSION.size(), JSON_EXTENSION)
                        == 0) {
                    account_file = entry_path;
                    is_candidate = true;
                }

                if (is_candidate) {
                    std::string bytes;
                    if (!read_file_bytes(account_file, bytes)) {
                        out_error_message = "failed to read an account record under accounts directory.";
                        return false;
                    }

                    const auto decoded = rots::persistence_codec::decode_account(bytes);
                    if (!decoded) {
                        out_error_message = "failed to parse an account record under accounts directory.";
                        return false;
                    }

                    const rots::persistence_dto::AccountRecord& record = *decoded.value();
                    const bool is_directory_layout = (account_file.filename() == ACCOUNT_JSON_NAME);
                    const std::string normalized_email
                        = rots::account_domain::normalize_identity(record.normalized_email);
                    std::filesystem::path asset_dir;
                    if (!normalized_email.empty()) {
                        asset_dir = accounts_dir / bucket_for_name(normalized_email) / normalized_email;
                        const std::filesystem::path normalized_asset_dir = asset_dir.lexically_normal();
                        const std::filesystem::path account_parent = account_file.parent_path();
                        const std::filesystem::path normalized_account_parent = account_parent.lexically_normal();
                        if (is_directory_layout && normalized_asset_dir != normalized_account_parent) {
                            out_error_message = "refusing to restore: account record email does not match its directory path.";
                            return false;
                        }
                    } else if (is_directory_layout) {
                        asset_dir = account_file.parent_path();
                    }

                    out_accounts.push_back(ScannedAccount {
                        std::move(account_file),
                        std::move(asset_dir),
                        record
                    });
                }

                entry_iterator.increment(entry_iter_error);
                if (entry_iter_error) {
                    out_error_message = "failed while scanning account bucket directory.";
                    return false;
                }
            }

            bucket_iterator.increment(bucket_iter_error);
            if (bucket_iter_error) {
                out_error_message = "failed while scanning accounts directory.";
                return false;
            }
        }

        return true;
    }

    // Returns true when account lists normalized_char_name in characters or character_links.
    bool account_owns_character(
        const rots::persistence_dto::AccountRecord& record, std::string_view normalized_char_name)
    {
        for (const std::string& name : record.characters) {
            if (rots::account_domain::normalize_identity(name) == normalized_char_name) {
                return true;
            }
        }

        for (const rots::persistence_dto::AccountRecord::Link& link : record.character_links) {
            if (rots::account_domain::normalize_identity(link.character_name) == normalized_char_name) {
                return true;
            }
        }

        return false;
    }

    // Finds the unique account owning normalized_char_name, or sets out_owner_index to npos.
    bool find_character_owner(const std::vector<ScannedAccount>& accounts,
        std::string_view normalized_char_name, std::size_t& out_owner_index,
        std::string& out_error_message)
    {
        out_owner_index = std::numeric_limits<std::size_t>::max();
        for (std::size_t index = 0; index < accounts.size(); ++index) {
            if (!account_owns_character(accounts[index].record, normalized_char_name)) {
                continue;
            }

            if (out_owner_index != std::numeric_limits<std::size_t>::max()) {
                out_error_message = "character is linked to more than one account.";
                return false;
            }

            out_owner_index = index;
        }

        return true;
    }

    // Resolves and validates owned character, object, and exploits JSON paths under accounts_dir.
    bool resolve_owned_asset_paths(const std::filesystem::path& accounts_dir,
        const ScannedAccount& owner, std::string_view normalized_char_name,
        std::vector<std::filesystem::path>& out_paths, std::string& out_error_message)
    {
        out_paths.clear();
        if (owner.asset_dir.empty()) {
            out_error_message = "refusing to restore: owning account has no resolvable asset directory.";
            return false;
        }

        const std::string expected_character = std::string(normalized_char_name) + ".character.json";
        const std::string expected_objects = std::string(normalized_char_name) + ".objects.json";
        const std::string expected_exploits = std::string(normalized_char_name) + ".exploits.json";

        std::string character_rel = expected_character;
        std::string object_rel = expected_objects;
        std::string exploits_rel = expected_exploits;
        for (const rots::persistence_dto::AccountRecord::Link& link : owner.record.character_links) {
            if (rots::account_domain::normalize_identity(link.character_name) != normalized_char_name) {
                continue;
            }

            if (!link.character_path.empty()) {
                character_rel = link.character_path;
            }

            if (!link.object_path.empty()) {
                object_rel = link.object_path;
            }

            if (!link.exploits_path.empty()) {
                exploits_rel = link.exploits_path;
            }
            break;
        }

        if (character_rel != expected_character
            || !is_safe_asset_relative_path(object_rel, expected_objects)
            || exploits_rel != expected_exploits) {
            out_error_message = "refusing to restore: account-native asset paths are not safe canonical paths.";
            return false;
        }

        const std::array<std::filesystem::path, 3> candidates = {
            owner.asset_dir / character_rel,
            owner.asset_dir / object_rel,
            owner.asset_dir / exploits_rel
        };
        out_paths.reserve(candidates.size());
        for (const std::filesystem::path& candidate : candidates) {
            if (!verify_no_symlink_components_under(accounts_dir, candidate, out_error_message)) {
                out_paths.clear();
                return false;
            }
            out_paths.push_back(candidate);
        }

        return true;
    }

    // Refuses restore if another account-native character holds any idnum in target_idnums.
    // Fails closed on unreadable accounts, symlinks, or character records without exposing emails.
    bool check_account_idnum_collision(const std::filesystem::path& accounts_dir,
        const std::vector<ScannedAccount>& accounts, std::string_view normalized_target_name,
        const std::vector<long>& target_idnums, std::string& out_error_message)
    {
        if (target_idnums.empty()) {
            return true;
        }

        for (const ScannedAccount& account : accounts) {
            if (account.asset_dir.empty()) {
                continue;
            }

            std::unordered_set<std::string> checked_names;
            const auto check_character = [&](const std::string& raw_name,
                                             std::string_view link_character_path) -> bool {
                const std::string normalized_other = rots::account_domain::normalize_identity(raw_name);
                if (normalized_other.empty() || normalized_other == normalized_target_name) {
                    return true;
                }

                if (rots::account_domain::check_character_name(normalized_other).has_value()) {
                    out_error_message = "refusing to restore: account record contains an invalid character name.";
                    return false;
                }

                const auto [inserted_iterator, inserted] = checked_names.insert(normalized_other);
                if (!inserted) {
                    return true;
                }

                const std::string expected_character = normalized_other + ".character.json";
                std::string relative_character = expected_character;
                if (!link_character_path.empty()) {
                    if (!is_safe_asset_relative_path(link_character_path, expected_character)) {
                        out_error_message = "refusing to restore: account record contains an unsafe character path.";
                        return false;
                    }
                    relative_character = std::string(link_character_path);
                }

                const std::filesystem::path character_path = account.asset_dir / relative_character;
                if (!verify_no_symlink_components_under(accounts_dir, character_path, out_error_message)) {
                    return false;
                }

                std::filesystem::file_status status;
                if (!inspect_path_no_follow(character_path, status, "account character file", out_error_message)) {
                    return false;
                }

                if (status.type() == std::filesystem::file_type::not_found) {
                    return true;
                }

                if (status.type() != std::filesystem::file_type::regular) {
                    out_error_message = "failed to inspect an account-native character while checking idnum collisions.";
                    return false;
                }

                std::string bytes;
                if (!read_file_bytes(character_path, bytes)) {
                    out_error_message = "failed to read an account-native character while checking idnum collisions.";
                    return false;
                }

                const auto decoded = rots::persistence_codec::decode_character(bytes);
                if (!decoded) {
                    out_error_message = "failed to parse an account-native character while checking idnum collisions.";
                    return false;
                }

                const rots::persistence_dto::CharacterRecord& record = *decoded.value();
                const std::uint64_t stored_id = record.persistent_id.value();
                for (const long target_id : target_idnums) {
                    if (target_id > 0 && stored_id == static_cast<std::uint64_t>(target_id)) {
                        out_error_message = "refusing to restore: idnum " + std::to_string(target_id)
                            + " is already in use by account-native character '" + normalized_other + "'.";
                        return false;
                    }
                }
                return true;
            };

            for (const rots::persistence_dto::AccountRecord::Link& link : account.record.character_links) {
                if (!check_character(link.character_name, link.character_path)) {
                    return false;
                }
            }

            for (const std::string& character : account.record.characters) {
                if (!check_character(character, "")) {
                    return false;
                }
            }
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
                if (!entry_name.empty() && entry_name.front() == '.') {
                    iterator.increment(iter_error);
                    if (iter_error) {
                        out_error_message = "failed while scanning players bucket '" + std::string(bucket) + "' for idnum collisions.";
                        return false;
                    }
                    continue;
                }

                std::filesystem::file_status entry_status;
                if (!inspect_path_no_follow(entry_path, entry_status, "live legacy player entry", out_error_message)) {
                    return false;
                }

                if (entry_status.type() == std::filesystem::file_type::symlink) {
                    out_error_message = "refusing to restore: symlink encountered in players bucket '" + std::string(bucket) + "'.";
                    return false;
                }

                if (entry_status.type() == std::filesystem::file_type::regular) {
                    std::string base_name;
                    long versioned_idnum = 0;
                    const bool is_versioned = parse_versioned_player_filename(entry_name, base_name, versioned_idnum);
                    if (is_versioned) {
                        const std::string normalized_other = ascii::to_lower_copy(base_name);
                        if (normalized_other != normalized_target_name) {
                            const auto hit = std::find(target_idnums.begin(), target_idnums.end(), versioned_idnum);
                            if (hit != target_idnums.end()) {
                                out_error_message = "refusing to restore: idnum " + std::to_string(versioned_idnum)
                                    + " is already in use by live legacy character '" + normalized_other + "'.";
                                return false;
                            }

                            bool found = false;
                            long file_idnum = 0;
                            if (!parse_idnum_from_player_file(entry_path, found, file_idnum, out_error_message)) {
                                return false;
                            }

                            if (found) {
                                const auto file_hit = std::find(target_idnums.begin(), target_idnums.end(), file_idnum);
                                if (file_hit != target_idnums.end()) {
                                    out_error_message = "refusing to restore: idnum " + std::to_string(file_idnum)
                                        + " is already in use by live legacy character '" + normalized_other + "'.";
                                    return false;
                                }
                            }
                        }
                    } else if (entry_name.find('.') == std::string::npos) {
                        const std::string normalized_other = ascii::to_lower_copy(entry_name);
                        if (normalized_other != normalized_target_name) {
                            bool found = false;
                            long file_idnum = 0;
                            if (!parse_idnum_from_player_file(entry_path, found, file_idnum, out_error_message)) {
                                return false;
                            }

                            if (found) {
                                const auto file_hit = std::find(target_idnums.begin(), target_idnums.end(), file_idnum);
                                if (file_hit != target_idnums.end()) {
                                    out_error_message = "refusing to restore: idnum " + std::to_string(file_idnum)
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

    // Writes bytes to temp_path (0600 on POSIX) and atomically renames onto target_path.
    // Callers must verify that target_path stays within a trusted non-symlink subtree.
    bool write_file_atomic(const std::filesystem::path& target_path,
        std::string_view bytes, std::string& out_error_message)
    {
        std::filesystem::path temp_path = target_path;
        temp_path += ".tmp";

        std::filesystem::file_status temp_status;
        if (!inspect_path_no_follow(temp_path, temp_status, "temporary account file", out_error_message)) {
            return false;
        }

        if (temp_status.type() != std::filesystem::file_type::not_found
            && temp_status.type() != std::filesystem::file_type::regular) {
            out_error_message = "refusing to write temporary account file over non-regular entry.";
            return false;
        }

        std::filesystem::file_status target_status;
        if (!inspect_path_no_follow(target_path, target_status, "account file", out_error_message)) {
            return false;
        }

        if (target_status.type() != std::filesystem::file_type::regular) {
            out_error_message = "refusing to replace non-regular account file.";
            return false;
        }

        const auto cleanup_temp = [&]() -> void {
            std::error_code remove_error;
            std::filesystem::remove(temp_path, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                out_error_message += " (also failed to remove temporary account file)";
            }
        };

        // Remove any existing regular temp file so stale loose permissions are never inherited.
        if (temp_status.type() == std::filesystem::file_type::regular) {
            std::error_code remove_existing_error;
            std::filesystem::remove(temp_path, remove_existing_error);
            if (remove_existing_error && remove_existing_error != std::errc::no_such_file_or_directory) {
                out_error_message = "failed to clear previous temporary account file.";
                return false;
            }
        }

        // Create empty temp file, clamp to 0600 on POSIX, re-verify regular, then write secrets.
        {
            std::ofstream create_empty(temp_path, std::ios::binary | std::ios::trunc);
            if (!create_empty.is_open()) {
                out_error_message = "failed to create temporary account file.";
                return false;
            }
            create_empty.close();
            if (!create_empty.good()) {
                out_error_message = "failed to initialize temporary account file.";
                cleanup_temp();
                return false;
            }
        }

        std::error_code perm_error;
        std::filesystem::permissions(temp_path,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow,
            perm_error);
        if (perm_error) {
            out_error_message = "failed to restrict temporary account file permissions.";
            cleanup_temp();
            return false;
        }

        if (!inspect_path_no_follow(temp_path, temp_status, "temporary account file", out_error_message)) {
            cleanup_temp();
            return false;
        }

        if (temp_status.type() != std::filesystem::file_type::regular) {
            out_error_message = "temporary account file is no longer a regular file.";
            cleanup_temp();
            return false;
        }

        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            out_error_message = "failed to open temporary account file for writing.";
            cleanup_temp();
            return false;
        }

        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output.good()) {
            out_error_message = "failed to write temporary account file.";
            cleanup_temp();
            return false;
        }

        if (!inspect_path_no_follow(target_path, target_status, "account file", out_error_message)) {
            cleanup_temp();
            return false;
        }

        if (target_status.type() != std::filesystem::file_type::regular) {
            out_error_message = "refusing to replace non-regular account file.";
            cleanup_temp();
            return false;
        }

        std::error_code rename_error;
        std::filesystem::rename(temp_path, target_path, rename_error);
        if (rename_error) {
            out_error_message = "failed to replace account file.";
            cleanup_temp();
            return false;
        }

        return true;
    }

    // Stages removal of character JSON assets, atomically removes the character from account.json,
    // and deletes staged assets afterwards. Sets out_account_committed to true immediately after
    // account.json is replaced on disk so callers never roll back restored legacy files on a
    // post-commit cleanup failure.
    bool unlink_and_delete_account_character(const std::filesystem::path& accounts_dir,
        ScannedAccount& owner, std::string_view normalized_char_name,
        const std::vector<std::filesystem::path>& asset_paths, std::int64_t now_seconds,
        bool& out_account_committed, std::string& out_error_message)
    {
        out_account_committed = false;
        if (!verify_no_symlink_components_under(accounts_dir, owner.account_file, out_error_message)) {
            return false;
        }

        // Tracks one character JSON asset renamed aside while updating account.json.
        struct StagedRemoval {
            // Live path of the character asset file.
            std::filesystem::path original_path;
            // Temporary .delete-pending path held until account.json is replaced.
            std::filesystem::path staged_path;
            // True once original_path was renamed to staged_path.
            bool moved = false;
        };

        std::vector<StagedRemoval> removals;
        removals.reserve(asset_paths.size());
        for (const std::filesystem::path& asset_path : asset_paths) {
            std::filesystem::path staged_path = asset_path;
            staged_path += ".delete-pending";
            removals.push_back(StagedRemoval {
                asset_path,
                std::move(staged_path),
                false
            });
        }

        const auto restore_staged = [&]() -> void {
            std::size_t failed_count = 0;
            for (auto iterator = removals.rbegin(); iterator != removals.rend(); ++iterator) {
                if (!iterator->moved) {
                    continue;
                }
                std::error_code restore_error;
                std::filesystem::rename(iterator->staged_path, iterator->original_path, restore_error);
                if (restore_error) {
                    ++failed_count;
                }
            }

            if (failed_count > 0) {
                out_error_message += " (also failed to restore " + std::to_string(failed_count)
                    + " staged .delete-pending file(s))";
            }
        };

        for (StagedRemoval& removal : removals) {
            std::filesystem::file_status original_status;
            if (!inspect_path_no_follow(removal.original_path, original_status, "account character asset", out_error_message)) {
                restore_staged();
                return false;
            }

            if (original_status.type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (original_status.type() != std::filesystem::file_type::regular) {
                out_error_message = "refusing to unlink non-regular account character asset.";
                restore_staged();
                return false;
            }

            std::error_code remove_stale_error;
            std::filesystem::file_status staged_status;
            if (!inspect_path_no_follow(removal.staged_path, staged_status, "staged account removal", out_error_message)) {
                restore_staged();
                return false;
            }

            if (staged_status.type() == std::filesystem::file_type::symlink) {
                out_error_message = "refusing to overwrite symlink during account unlink.";
                restore_staged();
                return false;
            }

            if (staged_status.type() != std::filesystem::file_type::not_found) {
                std::filesystem::remove(removal.staged_path, remove_stale_error);
                if (remove_stale_error) {
                    out_error_message = "failed to clear previous staged removal file.";
                    restore_staged();
                    return false;
                }
            }

            std::error_code move_error;
            std::filesystem::rename(removal.original_path, removal.staged_path, move_error);
            if (move_error) {
                out_error_message = "failed to stage account character asset for deletion.";
                restore_staged();
                return false;
            }
            removal.moved = true;
        }

        rots::persistence_dto::AccountRecord updated = owner.record;
        updated.characters.erase(
            std::remove_if(updated.characters.begin(), updated.characters.end(),
                [&](const std::string& name) -> bool {
                    return rots::account_domain::normalize_identity(name) == normalized_char_name;
                }),
            updated.characters.end());
        updated.character_links.erase(
            std::remove_if(updated.character_links.begin(), updated.character_links.end(),
                [&](const rots::persistence_dto::AccountRecord::Link& link) -> bool {
                    return rots::account_domain::normalize_identity(link.character_name) == normalized_char_name;
                }),
            updated.character_links.end());
        if (rots::account_domain::normalize_identity(updated.last_played_character) == normalized_char_name) {
            updated.last_played_character.clear();
        }
        updated.updated_at = now_seconds;

        const auto encoded = rots::persistence_codec::encode_account(updated);
        if (!encoded) {
            out_error_message = "failed to encode updated account record.";
            restore_staged();
            return false;
        }

        const std::string& encoded_bytes = *encoded.value();
        if (!write_file_atomic(owner.account_file, encoded_bytes, out_error_message)) {
            restore_staged();
            return false;
        }

        out_account_committed = true;
        owner.record = std::move(updated);
        std::size_t pending_cleanup_failures = 0;
        for (const StagedRemoval& removal : removals) {
            if (!removal.moved) {
                continue;
            }
            std::error_code remove_error;
            std::filesystem::remove(removal.staged_path, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                ++pending_cleanup_failures;
            }
        }

        if (pending_cleanup_failures > 0) {
            out_error_message = "account record updated, but failed to remove "
                + std::to_string(pending_cleanup_failures)
                + " staged .delete-pending character asset(s); remove them manually.";
            return false;
        }

        return true;
    }

    // Refuses --unlink unless the owner's character JSON exists and its persistent_id matches
    // one of archived_idnums, preventing deletion of a reused-name character belonging to someone else.
    bool verify_owner_character_matches_archived_idnums(
        const std::filesystem::path& character_path, const std::vector<long>& archived_idnums,
        std::string& out_error_message)
    {
        if (archived_idnums.empty()) {
            out_error_message = "refusing to unlink: archived bundle has no verified positive idnum to match against the active account character.";
            return false;
        }

        std::filesystem::file_status status;
        if (!inspect_path_no_follow(character_path, status, "active account character file", out_error_message)) {
            return false;
        }

        if (status.type() != std::filesystem::file_type::regular) {
            out_error_message = "refusing to unlink: active account character file is missing or not a regular file.";
            return false;
        }

        std::string bytes;
        if (!read_file_bytes(character_path, bytes)) {
            out_error_message = "refusing to unlink: failed to read active account character file.";
            return false;
        }

        const auto decoded = rots::persistence_codec::decode_character(bytes);
        if (!decoded) {
            out_error_message = "refusing to unlink: failed to parse active account character file.";
            return false;
        }

        const rots::persistence_dto::CharacterRecord& record = *decoded.value();
        const std::uint64_t active_id = record.persistent_id.value();
        for (const long archived_id : archived_idnums) {
            if (archived_id > 0 && active_id == static_cast<std::uint64_t>(archived_id)) {
                return true;
            }
        }

        out_error_message = "refusing to unlink: active account character idnum ("
            + std::to_string(active_id)
            + ") does not match any idnum in the archived bundle.";
        return false;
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
    bool collect_linked_runtime_files(const std::filesystem::path& lib,
        std::string_view normalized_char_name, std::vector<std::filesystem::path>& out_files,
        std::string& out_error_message)
    {
        out_files.clear();
        const std::string bucket = bucket_for_name(normalized_char_name);
        const std::string name(normalized_char_name);
        const std::array<std::filesystem::path, 2> candidates = {
            lib / "plrobjs" / bucket / (name + ".obj"),
            lib / "exploits" / bucket / (name + ".exploits")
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
            const std::filesystem::file_status status
                = std::filesystem::symlink_status(pending, status_error);
            if (status.type() != std::filesystem::file_type::not_found) {
                out_error_message = "refusing to restore: '" + pending_text
                    + "' exists or could not be inspected; an interrupted restore may have left it.";
                return false;
            }

            std::error_code rename_error;
            std::filesystem::rename(file, pending, rename_error);
            if (rename_error) {
                const std::string rename_error_text = rename_error.message();
                out_error_message = "failed to set aside a live file as '" + pending_text
                    + "': " + rename_error_text;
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
            const std::filesystem::file_status status
                = std::filesystem::symlink_status(file, status_error);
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
        if (bundles.empty()) {
            out_error_message = "no archived bundles found.";
            return false;
        }

        if (requested_bundle_id.has_value()) {
            for (const legacy_archive::BundleSummary& bundle : bundles) {
                if (bundle.bundle_id == *requested_bundle_id) {
                    out_selected = &bundle;
                    return true;
                }
            }
            out_error_message = "bundle '" + *requested_bundle_id + "' not found.";
            return false;
        }

        if (bundles.size() > 1) {
            out_error_message = "multiple archived bundles found; pass --bundle <id>. Available:";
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

    if (const std::optional<rots::account_domain::IdentityError> name_error
            = rots::account_domain::check_character_name(options.character_name);
        name_error.has_value()) {
        const std::string_view error_text = rots::account_domain::describe(*name_error);
        emit_error(err, error_text);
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
    const std::string normalized_character_name
        = rots::account_domain::normalize_identity(options.character_name);
    std::vector<ScannedAccount> accounts;
    if (!scan_accounts_on_disk(options.lib, accounts, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    std::size_t owner_index = std::numeric_limits<std::size_t>::max();
    if (!find_character_owner(accounts, normalized_character_name, owner_index, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const std::filesystem::path accounts_dir = options.lib / "accounts";
    std::vector<long> archived_idnums;
    if (!resolve_archived_idnums(*selected_bundle, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    if (!check_account_idnum_collision(
            accounts_dir, accounts, normalized_character_name, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    if (!check_live_legacy_idnum_collision(
            options.lib, normalized_character_name, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const bool has_owner = (owner_index != std::numeric_limits<std::size_t>::max());
    if (has_owner && !options.unlink) {
        emit_error(err, "character '" + options.character_name
                + "' is currently linked to an account; pass --unlink to back up the account-native"
                + " JSON files and any plrobjs/ and exploits/ files its saves left under"
                + " <dir>/legacy_archive/ and then delete the account copy.");
        return EXIT_CODE_FAILURE;
    }

    if (!has_owner && options.unlink) {
        emit_error(err, "--unlink was given, but character '" + options.character_name
                + "' is not linked to any account; omit --unlink to restore as unlinked.");
        return EXIT_CODE_FAILURE;
    }

    std::vector<std::filesystem::path> account_asset_paths;
    if (has_owner) {
        if (!resolve_owned_asset_paths(
                accounts_dir, accounts[owner_index], normalized_character_name,
                account_asset_paths, error_message)) {
            emit_error(err, error_message);
            return EXIT_CODE_FAILURE;
        }

        if (!verify_owner_character_matches_archived_idnums(
                account_asset_paths[0], archived_idnums, error_message)) {
            emit_error(err, error_message);
            return EXIT_CODE_FAILURE;
        }
    }

    // Runtime files are backed up and set aside first: restore_bundle refuses to overwrite live
    // files, and an object file can hold a save that never reached objects.json.
    legacy_archive::AccountBackupResult backup_result;
    std::vector<std::filesystem::path> set_aside;
    if (has_owner) {
        std::vector<std::filesystem::path> runtime_files;
        if (!collect_linked_runtime_files(
                options.lib, normalized_character_name, runtime_files, error_message)) {
            emit_error(err, error_message);
            return EXIT_CODE_FAILURE;
        }

        // Kept apart from account_asset_paths, whose files the unlink deletes.
        std::vector<std::filesystem::path> files_to_backup = account_asset_paths;
        files_to_backup.insert(files_to_backup.end(), runtime_files.begin(), runtime_files.end());
        const long backup_time = current_time_in_seconds();
        long backup_idnum = 0;
        if (!archived_idnums.empty()) {
            backup_idnum = archived_idnums.front();
        }

        std::string backup_error;
        if (!legacy_archive::backup_replaced_account_files(options.lib, options.character_name,
                backup_time, backup_idnum, files_to_backup, backup_result, backup_error)) {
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
    if (!legacy_archive::restore_bundle(
            options.lib, options.character_name, selected_bundle_id, restored, error_message)) {
        std::string undo_note;
        if (has_owner) {
            undo_note = undo_account_backup(backup_result, set_aside);
        }

        emit_error(err, error_message + undo_note);
        return EXIT_CODE_FAILURE;
    }

    if (!error_message.empty()) {
        emit_error(err, "warning: " + error_message);
    }

    bool unlinked = false;
    if (has_owner) {
        const std::int64_t now_seconds = current_time_in_seconds();
        bool account_committed = false;
        if (!unlink_and_delete_account_character(accounts_dir, accounts[owner_index],
                normalized_character_name, account_asset_paths, now_seconds,
                account_committed, error_message)) {
            std::string backup_note;
            if (!backup_result.backup_id.empty()) {
                backup_note = " (account backup retained as '" + backup_result.backup_id + "')";
            }

            if (account_committed) {
                emit_error(err, "warning: " + error_message + backup_note);
                unlinked = true;
            } else {
                std::string rollback_failures;
                rollback_restored_files(restored.restored_files, rollback_failures);
                backup_note += put_files_back(set_aside);
                if (rollback_failures.empty()) {
                    emit_error(err, "failed to unlink account copy for '" + options.character_name
                            + "' (restored files removed)" + backup_note + ": " + error_message);
                } else {
                    emit_error(err, "failed to unlink account copy" + backup_note
                            + ": " + error_message + "; could not remove restored file(s): "
                            + rollback_failures);
                }
                return EXIT_CODE_FAILURE;
            }
        } else {
            unlinked = true;
        }

        for (const std::filesystem::path& file : set_aside) {
            const std::filesystem::path pending = pending_path_for(file);
            std::error_code remove_error;
            std::filesystem::remove(pending, remove_error);
            if (remove_error) {
                const std::string pending_text = pending.string();
                emit_error(err, "warning: could not remove '" + pending_text
                        + "', which is already backed up.");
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
