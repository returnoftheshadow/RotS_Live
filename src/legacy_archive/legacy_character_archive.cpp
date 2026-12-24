#include "rots/legacy_archive/legacy_character_archive.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/storage_keys/portable_name.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace legacy_archive {
namespace {

    namespace keys = rots::storage_keys;

    // Prefix used for reversible escaping of Windows reserved stems and literal "u-" prefixes.
    constexpr std::string_view PORTABLE_PREFIX = "u-";
    // Prefix used for write-once replaced account-native backups under the archive root.
    constexpr std::string_view REPLACED_ACCOUNT_PREFIX = "replaced-account-";
    // Upper bound on collision suffixes probed when reserving one bundle directory.
    constexpr int MAX_BUNDLE_SEQUENCE = 10000;
    // Subdirectories stored inside each bundle and mirrored under the live lib root.
    constexpr std::array<std::string_view, 3> ARCHIVE_SUBDIRECTORIES = { "players", "plrobjs", "exploits" };

    // Windows device names that legacy archives may hold unescaped on disk.
    constexpr std::array<std::string_view, 4> ONCE_UNESCAPED_DEVICES = { "com0", "lpt0", "conin$", "conout$" };

    // Distinguishes mandatory legacy files from optional sidecar files during archiving.
    enum class FileRequirement {
        REQUIRED, // Archiving fails when the file is missing or empty.
        OPTIONAL // Missing or empty paths are skipped.
    };

    // Parsed numeric components of a bundle ID for numeric rather than lexicographic ordering.
    struct ParsedBundleId {
        // True when the bundle ID matches <migrated_at>-<idnum> or <migrated_at>-<idnum>-<seq>.
        bool valid = false;
        // Unix timestamp component.
        std::uint64_t migrated_at = 0;
        // Player idnum component.
        std::uint64_t idnum = 0;
        // Collision sequence component (1 when omitted).
        std::uint64_t sequence = 1;
    };

    // Appends detail to in_out_error_message without hiding an earlier diagnostic.
    void append_error(std::string& in_out_error_message, std::string_view detail)
    {
        if (detail.empty()) {
            return;
        }

        if (in_out_error_message.empty()) {
            in_out_error_message = detail;
        } else {
            in_out_error_message += ' ';
            in_out_error_message += detail;
        }
    }

    // Replaces ASCII control bytes and C1 control bytes so untrusted filenames cannot spoof
    // diagnostics or terminal output.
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

    // Returns true when segment is a safe single filename component across POSIX and Windows.
    bool is_safe_single_segment(std::string_view segment)
    {
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }

        const char last = segment.back();
        if (last == ' ' || last == '.') {
            return false;
        }

        for (const char character : segment) {
            const unsigned char unsigned_char = static_cast<unsigned char>(character);
            if (unsigned_char < 0x20 || unsigned_char == 0x7f
                || character == '/' || character == '\\' || character == ':') {
                return false;
            }
        }

        return true;
    }

    // Returns true when segment begins with "u-" in any ASCII letter case.
    bool starts_with_portable_prefix(std::string_view segment)
    {
        return ascii::starts_with_ignoring_case(segment, PORTABLE_PREFIX);
    }

    // Returns true when segment may also exist unescaped on disk; limited to these names because
    // probing other Windows device names can fail.
    bool may_be_stored_unescaped(std::string_view segment)
    {
        const std::optional<std::string_view> device = keys::reserved_device_name(segment);
        if (!device) {
            return false;
        }

        const auto found = std::find(ONCE_UNESCAPED_DEVICES.begin(), ONCE_UNESCAPED_DEVICES.end(), *device);
        return found != ONCE_UNESCAPED_DEVICES.end();
    }

    // Parses an unsigned base-10 integer strictly without leading/trailing noise.
    bool parse_uint64(std::string_view text, std::uint64_t& out_value)
    {
        if (text.empty()) {
            return false;
        }

        std::uint64_t value = 0;
        const char* const end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc() || parsed.ptr != end) {
            return false;
        }

        out_value = value;
        return true;
    }

    // Parses <migrated_at>-<idnum>[-<seq>] so sequence 10 sorts after sequence 2.
    ParsedBundleId parse_bundle_id(std::string_view bundle_id)
    {
        ParsedBundleId parsed;
        const std::size_t first_dash = bundle_id.find('-');
        if (first_dash == std::string_view::npos) {
            return parsed;
        }

        const std::size_t second_dash = bundle_id.find('-', first_dash + 1);
        const std::string_view timestamp_part = bundle_id.substr(0, first_dash);
        std::string_view idnum_part;
        std::string_view sequence_part;
        if (second_dash == std::string_view::npos) {
            idnum_part = bundle_id.substr(first_dash + 1);
        } else {
            idnum_part = bundle_id.substr(first_dash + 1, second_dash - first_dash - 1);
            sequence_part = bundle_id.substr(second_dash + 1);
            if (sequence_part.find('-') != std::string_view::npos) {
                return parsed;
            }
        }

        if (!parse_uint64(timestamp_part, parsed.migrated_at)) {
            return parsed;
        }

        if (!parse_uint64(idnum_part, parsed.idnum)) {
            return parsed;
        }

        if (second_dash != std::string_view::npos && sequence_part.empty()) {
            return parsed;
        }

        if (!sequence_part.empty()) {
            const bool parsed_sequence = parse_uint64(sequence_part, parsed.sequence);
            if (!parsed_sequence || parsed.sequence == 0) {
                return parsed;
            }
        }

        parsed.valid = true;
        return parsed;
    }

    // Returns true when entry_name is normalized_name followed by five numbers.
    bool is_versioned_player_entry(std::string_view entry_name, std::string_view normalized_name)
    {
        const std::optional<keys::LegacyPlayerFileName> parsed
            = keys::parse_player_file_name(entry_name);
        return parsed && parsed->name == normalized_name
            && parsed->fields == keys::PlayerFileFields::NUMBERS;
    }

    // Checks non-following symlink_status of path, distinguishing missing from error.
    bool inspect_symlink_status(const std::filesystem::path& path,
        std::filesystem::file_status& out_status, std::string& out_error_message)
    {
        std::error_code error;
        out_status = std::filesystem::symlink_status(path, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            const std::string path_text = path.string();
            const std::string error_text = error.message();
            out_error_message = "Failed to inspect '" + path_text + "': " + error_text;
            return false;
        }

        if (error == std::errc::no_such_file_or_directory) {
            out_status = std::filesystem::file_status(std::filesystem::file_type::not_found);
        }

        return true;
    }

    // Creates a single directory with owner-only permissions without following symlinks.
    bool create_directory_private(const std::filesystem::path& directory,
        std::string& out_error_message)
    {
        std::filesystem::file_status status;
        if (!inspect_symlink_status(directory, status, out_error_message)) {
            return false;
        }

        if (status.type() == std::filesystem::file_type::directory) {
            return true;
        }

        if (status.type() != std::filesystem::file_type::not_found) {
            const std::string directory_text = directory.string();
            out_error_message = "Path '" + directory_text + "' exists and is not a directory.";
            return false;
        }

        std::error_code create_error;
        const bool created = std::filesystem::create_directory(directory, create_error);
        if (create_error && create_error != std::errc::file_exists) {
            const std::string directory_text = directory.string();
            const std::string create_error_text = create_error.message();
            out_error_message = "Failed to create directory '" + directory_text + "': " + create_error_text;
            return false;
        }

        if (!created) {
            std::filesystem::file_status recheck_status;
            if (!inspect_symlink_status(directory, recheck_status, out_error_message)) {
                return false;
            }

            if (recheck_status.type() != std::filesystem::file_type::directory) {
                const std::string directory_text = directory.string();
                out_error_message = "Path '" + directory_text + "' exists and is not a directory.";
                return false;
            }

            return true;
        }

        std::error_code perm_error;
        std::filesystem::permissions(
            directory, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow, perm_error);
        if (perm_error) {
            std::error_code remove_error;
            std::filesystem::remove(directory, remove_error);
            const std::string directory_text = directory.string();
            const std::string perm_error_text = perm_error.message();
            out_error_message = "Failed to restrict permissions on '" + directory_text + "': " + perm_error_text;
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                const std::string remove_error_text = remove_error.message();
                append_error(out_error_message,
                    "Also failed to remove newly created directory: " + remove_error_text);
            }
            return false;
        }

        return true;
    }

    // Appends <root>/legacy_archive/<bucket>/<folder_name> to out_folders when it exists.
    // Fails if the folder or any ancestor under root_directory is a symlink or not a directory.
    bool append_existing_folder(const std::filesystem::path& root_directory,
        std::string_view bucket, std::string_view folder_name,
        std::vector<std::filesystem::path>& out_folders, std::string& out_error_message)
    {
        std::filesystem::path current = root_directory;
        const std::array<std::string_view, 3> parts = { ARCHIVE_ROOT_NAME, bucket, folder_name };
        for (const std::string_view part : parts) {
            current /= part;
            std::filesystem::file_status status;
            if (!inspect_symlink_status(current, status, out_error_message)) {
                return false;
            }

            if (status.type() == std::filesystem::file_type::not_found) {
                out_error_message.clear();
                return true;
            }

            if (status.type() != std::filesystem::file_type::directory) {
                const std::string current_text = current.string();
                out_error_message = "Archive path '" + current_text + "' is not a regular directory.";
                return false;
            }
        }

        out_folders.push_back(std::move(current));
        out_error_message.clear();
        return true;
    }

    // Populates out_folders with existing archive directories for normalized_name (unescaped
    // folder first when applicable, then the encoded folder).
    bool find_character_folders(const std::filesystem::path& root_directory,
        std::string_view normalized_name, std::vector<std::filesystem::path>& out_folders,
        std::string& out_error_message)
    {
        out_folders.clear();
        const std::string_view bucket = keys::player_folder(normalized_name);
        const bool check_unescaped = may_be_stored_unescaped(normalized_name);
        if (check_unescaped) {
            if (!append_existing_folder(
                    root_directory, bucket, normalized_name, out_folders, out_error_message)) {
                return false;
            }
        }

        const std::string encoded_name = encode_portable_segment(normalized_name);
        return append_existing_folder(
            root_directory, bucket, encoded_name, out_folders, out_error_message);
    }

    // Ensures target directory exists relative to root_directory without following symlinks.
    bool ensure_archive_path_private(const std::filesystem::path& root_directory,
        std::string_view bucket, std::string_view encoded_name,
        std::filesystem::path& out_char_dir, std::string& out_error_message)
    {
        const std::filesystem::path archive_root = root_directory / ARCHIVE_ROOT_NAME;
        if (!create_directory_private(archive_root, out_error_message)) {
            return false;
        }

        const std::filesystem::path bucket_dir = archive_root / bucket;
        if (!create_directory_private(bucket_dir, out_error_message)) {
            return false;
        }

        out_char_dir = bucket_dir / encoded_name;
        return create_directory_private(out_char_dir, out_error_message);
    }

    // Removes an empty non-symlink directory; appends unexpected errors to out_error_message when non-null.
    void remove_empty_directory_best_effort(const std::filesystem::path& directory,
        std::string* out_error_message = nullptr)
    {
        std::filesystem::file_status status;
        std::string inspect_error;
        if (!inspect_symlink_status(directory, status, inspect_error)) {
            if (out_error_message != nullptr) {
                append_error(*out_error_message, inspect_error);
            }
            return;
        }

        if (status.type() != std::filesystem::file_type::directory) {
            return;
        }

        std::error_code error;
        const bool is_empty = std::filesystem::is_empty(directory, error);
        if (error) {
            if (out_error_message != nullptr) {
                const std::string directory_text = directory.string();
                const std::string error_text = error.message();
                append_error(*out_error_message,
                    "Failed to check emptiness of '" + directory_text + "': " + error_text);
            }
            return;
        }

        if (!is_empty) {
            return;
        }

        std::filesystem::remove(directory, error);
        if (error && error != std::errc::no_such_file_or_directory && out_error_message != nullptr) {
            const std::string directory_text = directory.string();
            const std::string error_text = error.message();
            append_error(*out_error_message,
                "Failed to remove empty directory '" + directory_text + "': " + error_text);
        }
    }

    // Removes empty archive subdirectories and the bundle directory itself; appends unexpected
    // errors to *out_error_message when non-null.
    void cleanup_empty_bundle_tree(const std::filesystem::path& bundle_dir,
        std::string* out_error_message = nullptr)
    {
        for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
            const std::filesystem::path subdir_path = bundle_dir / subdir;
            remove_empty_directory_best_effort(subdir_path, out_error_message);
        }

        remove_empty_directory_best_effort(bundle_dir, out_error_message);
    }

    // Copies source to destination with owner-only permissions and preserves mtime when possible.
    // On true return, out_error_message may contain non-fatal permission or timestamp warnings.
    bool copy_file_private_preserving_mtime(const std::filesystem::path& source,
        const std::filesystem::path& destination, std::string& out_error_message)
    {
        out_error_message.clear();
        std::error_code time_error;
        const std::filesystem::file_time_type original_mtime = std::filesystem::last_write_time(source, time_error);
        if (time_error) {
            const std::string source_text = source.string();
            const std::string time_error_text = time_error.message();
            out_error_message = "Failed to read timestamp of '" + source_text + "': " + time_error_text;
            return false;
        }

        std::error_code copy_error;
        const bool copied = std::filesystem::copy_file(
            source, destination, std::filesystem::copy_options::none, copy_error);
        if (!copied || copy_error) {
            const std::string source_text = source.string();
            const std::string destination_text = destination.string();
            const std::string copy_error_text = copy_error.message();
            out_error_message = "Failed to copy '" + source_text + "' to '" + destination_text + "': " + copy_error_text;
            // Never remove a pre-existing destination if copy_file refused to overwrite it.
            if (copy_error && copy_error != std::errc::file_exists) {
                std::error_code cleanup_error;
                std::filesystem::remove(destination, cleanup_error);
                if (cleanup_error && cleanup_error != std::errc::no_such_file_or_directory) {
                    const std::string cleanup_error_text = cleanup_error.message();
                    append_error(out_error_message,
                        "Partial destination cleanup failed for '" + destination_text + "': " + cleanup_error_text);
                }
            }
            return false;
        }

        std::error_code perm_error;
        const std::filesystem::perms owner_rw = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
        std::filesystem::permissions(
            destination, owner_rw, std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow, perm_error);
        if (perm_error) {
            const std::string destination_text = destination.string();
            const std::string perm_error_text = perm_error.message();
            append_error(out_error_message,
                "Failed to restrict permissions on '" + destination_text + "': " + perm_error_text);
        }

        std::error_code set_time_error;
        std::filesystem::last_write_time(destination, original_mtime, set_time_error);
        if (set_time_error) {
            const std::string destination_text = destination.string();
            const std::string set_time_error_text = set_time_error.message();
            append_error(out_error_message,
                "Failed to preserve timestamp on '" + destination_text + "': " + set_time_error_text);
        }

        return true;
    }

    // Moves source to destination without overwriting existing files or symlinks.
    // Falls back to copy + timestamp + remove on cross-device links.
    bool move_file_preserving_metadata(const std::filesystem::path& source,
        const std::filesystem::path& destination, std::string& out_error_message)
    {
        std::filesystem::file_status destination_status;
        if (!inspect_symlink_status(destination, destination_status, out_error_message)) {
            return false;
        }

        if (destination_status.type() != std::filesystem::file_type::not_found) {
            const std::string destination_text = destination.string();
            out_error_message = "Refusing to overwrite existing file '" + destination_text + "'.";
            return false;
        }

        const std::filesystem::path parent_directory = destination.parent_path();
        if (!parent_directory.empty()) {
            if (!create_directory_private(parent_directory, out_error_message)) {
                return false;
            }
        }

        std::error_code error;
        std::filesystem::rename(source, destination, error);
        if (!error) {
            out_error_message.clear();
            return true;
        }

        if (error != std::errc::cross_device_link) {
            const std::string source_text = source.string();
            const std::string destination_text = destination.string();
            const std::string error_text = error.message();
            out_error_message = "Failed to move '" + source_text + "' to '" + destination_text + "': " + error_text;
            return false;
        }

        std::string metadata_warnings;
        if (!copy_file_private_preserving_mtime(source, destination, metadata_warnings)) {
            out_error_message = metadata_warnings;
            return false;
        }

        std::error_code remove_error;
        std::filesystem::remove(source, remove_error);
        if (remove_error) {
            std::error_code cleanup_error;
            std::filesystem::remove(destination, cleanup_error);
            const std::string source_text = source.string();
            const std::string remove_error_text = remove_error.message();
            out_error_message = "Failed to remove original file '" + source_text + "' after cross-device copy: " + remove_error_text;
            if (cleanup_error && cleanup_error != std::errc::no_such_file_or_directory) {
                const std::string destination_text = destination.string();
                const std::string cleanup_error_text = cleanup_error.message();
                append_error(out_error_message,
                    "Cleanup also failed for '" + destination_text + "': " + cleanup_error_text);
            }
            return false;
        }

        out_error_message = std::move(metadata_warnings);
        return true;
    }

    // Fails if folder already holds an unescaped copy of file_name, which would create an
    // ambiguous bundle.
    bool check_no_unescaped_copy(const std::filesystem::path& folder, std::string_view file_name,
        std::string& out_error_message)
    {
        if (!may_be_stored_unescaped(file_name)) {
            return true;
        }

        const std::filesystem::path unescaped = folder / file_name;
        std::filesystem::file_status status;
        if (!inspect_symlink_status(unescaped, status, out_error_message)) {
            return false;
        }

        if (status.type() != std::filesystem::file_type::not_found) {
            const std::string unescaped_text = unescaped.string();
            out_error_message = "Refusing to store a second copy of '" + unescaped_text + "'.";
            return false;
        }

        return true;
    }

    // Moves one regular legacy file into bundle_dir/<subdir>/<encoded_basename> and appends the
    // move record to out_moved. Rejects symlinks and non-regular files.
    // On true return, appends non-fatal permission or timestamp warnings to in_out_error_message;
    // on false return, replaces in_out_error_message with the failure diagnostic.
    bool archive_one_file(const std::filesystem::path& source, const std::filesystem::path& bundle_dir,
        std::string_view subdirectory, std::string_view label, FileRequirement requirement,
        std::vector<ArchivedFile>& out_moved, std::string& in_out_error_message)
    {
        if (source.empty()) {
            if (requirement == FileRequirement::REQUIRED) {
                const std::string label_text(label);
                in_out_error_message = "Failed to retire " + label_text + ": path is empty.";
                return false;
            }
            return true;
        }

        std::filesystem::file_status status;
        std::string inspect_error;
        if (!inspect_symlink_status(source, status, inspect_error)) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            in_out_error_message = "Failed to retire " + label_text + " '" + source_text + "': " + inspect_error;
            return false;
        }

        if (status.type() == std::filesystem::file_type::not_found) {
            if (requirement == FileRequirement::REQUIRED) {
                const std::string label_text(label);
                const std::string source_text = source.string();
                in_out_error_message = "Failed to retire " + label_text + " '" + source_text + "': file does not exist.";
                return false;
            }
            return true;
        }

        if (status.type() != std::filesystem::file_type::regular) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            in_out_error_message = "Failed to retire " + label_text + " '" + source_text + "': source is not a regular file.";
            return false;
        }

        const std::filesystem::path filename = source.filename();
        const std::string filename_text = filename.string();
        if (!is_safe_single_segment(filename_text)) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            in_out_error_message = "Failed to retire " + label_text + " '" + source_text + "': unsafe filename.";
            return false;
        }

        const std::string encoded_name = encode_portable_segment(filename_text);
        const std::filesystem::path destination = bundle_dir / subdirectory / encoded_name;
        std::string move_error;
        const std::filesystem::path destination_folder = destination.parent_path();
        bool move_ok = check_no_unescaped_copy(destination_folder, filename_text, move_error);
        if (move_ok) {
            move_ok = move_file_preserving_metadata(source, destination, move_error);
        }

        if (!move_ok) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            in_out_error_message = "Failed to retire " + label_text + " '" + source_text + "': " + move_error;
            return false;
        }

        // Clamp moved archive files to owner-only read/write as defense in depth after rename.
        std::error_code perm_error;
        const std::filesystem::perms owner_rw = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
        std::filesystem::permissions(
            destination, owner_rw, std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow, perm_error);
        if (perm_error) {
            const std::string destination_text = destination.string();
            const std::string perm_error_text = perm_error.message();
            append_error(move_error,
                "Failed to restrict permissions on '" + destination_text + "': " + perm_error_text);
        }

        append_error(in_out_error_message, move_error);
        out_moved.push_back({ source, destination });
        return true;
    }

    // Returns true when decoded_basename belongs to normalized_name under subdirectory.
    bool is_expected_archived_filename(std::string_view subdirectory,
        std::string_view decoded_basename, std::string_view normalized_name)
    {
        if (subdirectory == "players") {
            return decoded_basename == normalized_name
                || is_versioned_player_entry(decoded_basename, normalized_name);
        }

        if (subdirectory == "plrobjs") {
            const std::string expected_object = std::string(normalized_name) + keys::LEGACY_INVENTORY_SUFFIX;
            return decoded_basename == expected_object;
        }

        if (subdirectory == "exploits") {
            const std::string expected_exploits = std::string(normalized_name) + keys::LEGACY_EXPLOITS_SUFFIX;
            return decoded_basename == expected_exploits;
        }

        return false;
    }

    // Returns true when players/<bucket>/ already holds a flat or versioned file for
    // normalized_name (ASCII case-insensitive for case-insensitive filesystems).
    // Also returns true with out_error_message set if the directory cannot be inspected or scanned.
    bool live_player_file_exists(const std::filesystem::path& players_bucket_dir,
        std::string_view normalized_name, std::string& out_error_message)
    {
        std::filesystem::file_status dir_status;
        if (!inspect_symlink_status(players_bucket_dir, dir_status, out_error_message)) {
            return true;
        }

        if (dir_status.type() == std::filesystem::file_type::not_found) {
            return false;
        }

        if (dir_status.type() != std::filesystem::file_type::directory) {
            const std::string dir_text = players_bucket_dir.string();
            out_error_message = "Path '" + dir_text + "' is not a directory.";
            return true;
        }

        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(players_bucket_dir, error);
        if (error) {
            const std::string dir_text = players_bucket_dir.string();
            const std::string error_text = error.message();
            out_error_message = "Failed to open '" + dir_text + "': " + error_text;
            return true;
        }

        while (iterator != end_iterator) {
            const std::filesystem::path entry_path = iterator->path();
            const std::filesystem::path entry_filename = entry_path.filename();
            const std::string entry_name = entry_filename.string();
            const std::string lower_entry_name = ascii::to_lower_copy(entry_name);
            if (lower_entry_name == normalized_name
                || is_versioned_player_entry(lower_entry_name, normalized_name)) {
                const std::string entry_path_text = entry_path.string();
                out_error_message = "Refusing to restore: live legacy player file '" + entry_path_text + "' already exists.";
                return true;
            }

            iterator.increment(error);
            if (error) {
                const std::string dir_text = players_bucket_dir.string();
                const std::string error_text = error.message();
                out_error_message = "Failed while scanning '" + dir_text + "': " + error_text;
                return true;
            }
        }

        return false;
    }

    // Collects regular non-symlink archived files under bundle_dir/{players,plrobjs,exploits}.
    // Rejects symlinks encountered as subdirectories or files.
    bool collect_bundle_files(const std::filesystem::path& bundle_dir,
        std::vector<std::string>& out_relative_files, std::string& out_error_message)
    {
        out_relative_files.clear();
        for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
            const std::filesystem::path subdir_path = bundle_dir / subdir;
            std::filesystem::file_status subdir_status;
            if (!inspect_symlink_status(subdir_path, subdir_status, out_error_message)) {
                return false;
            }

            if (subdir_status.type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (subdir_status.type() != std::filesystem::file_type::directory) {
                const std::string subdir_text = subdir_path.string();
                out_error_message = "Archive entry '" + subdir_text + "' is not a regular directory.";
                return false;
            }

            std::error_code error;
            const std::filesystem::directory_iterator end_iterator;
            std::filesystem::directory_iterator iterator(subdir_path, error);
            if (error) {
                const std::string subdir_text = subdir_path.string();
                const std::string error_text = error.message();
                out_error_message = "Failed to open '" + subdir_text + "': " + error_text;
                return false;
            }

            while (iterator != end_iterator) {
                const std::filesystem::path entry_path = iterator->path();
                std::filesystem::file_status entry_status;
                if (!inspect_symlink_status(entry_path, entry_status, out_error_message)) {
                    return false;
                }

                if (entry_status.type() == std::filesystem::file_type::symlink) {
                    const std::string entry_path_text = entry_path.string();
                    out_error_message = "Archive entry '" + entry_path_text + "' is a symlink and is refused.";
                    return false;
                }

                if (entry_status.type() == std::filesystem::file_type::regular) {
                    const std::filesystem::path entry_filename = entry_path.filename();
                    const std::string entry_name = entry_filename.string();
                    std::string relative_path = std::string(subdir) + "/" + entry_name;
                    out_relative_files.push_back(std::move(relative_path));
                }

                iterator.increment(error);
                if (error) {
                    const std::string subdir_text = subdir_path.string();
                    const std::string error_text = error.message();
                    out_error_message = "Failed while reading '" + subdir_text + "': " + error_text;
                    return false;
                }
            }
        }

        std::sort(out_relative_files.begin(), out_relative_files.end());
        out_error_message.clear();
        return true;
    }

    // Appends every non-empty bundle in char_dir to out_bundles, in directory order.
    bool append_bundles_in(const std::filesystem::path& char_dir,
        std::vector<BundleSummary>& out_bundles, std::string& out_error_message)
    {
        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(char_dir, error);
        if (error) {
            const std::string char_dir_text = char_dir.string();
            const std::string error_text = error.message();
            out_error_message = "Failed to open archive directory '" + char_dir_text + "': " + error_text;
            return false;
        }

        while (iterator != end_iterator) {
            const std::filesystem::path entry_path = iterator->path();
            std::filesystem::file_status entry_status;
            if (!inspect_symlink_status(entry_path, entry_status, out_error_message)) {
                return false;
            }

            if (entry_status.type() == std::filesystem::file_type::directory) {
                const std::filesystem::path entry_filename = entry_path.filename();
                const std::string bundle_id = entry_filename.string();
                const ParsedBundleId parsed = parse_bundle_id(bundle_id);
                if (parsed.valid) {
                    BundleSummary summary;
                    summary.bundle_id = bundle_id;
                    const std::uint64_t max_long = static_cast<std::uint64_t>(std::numeric_limits<long>::max());
                    if (parsed.idnum <= max_long) {
                        summary.idnum = static_cast<long>(parsed.idnum);
                    }
                    summary.bundle_dir = entry_path;
                    if (!collect_bundle_files(summary.bundle_dir, summary.relative_files, out_error_message)) {
                        return false;
                    }

                    if (!summary.relative_files.empty()) {
                        out_bundles.push_back(std::move(summary));
                    }
                }
            }

            iterator.increment(error);
            if (error) {
                const std::string char_dir_text = char_dir.string();
                const std::string error_text = error.message();
                out_error_message = "Failed while reading archive directory '" + char_dir_text + "': " + error_text;
                return false;
            }
        }

        return true;
    }

    // Sets out_taken to whether any of folders already holds an entry called candidate_id.
    bool is_bundle_id_taken(const std::vector<std::filesystem::path>& folders,
        std::string_view candidate_id, bool& out_taken, std::string& out_error_message)
    {
        out_taken = false;
        for (const std::filesystem::path& folder : folders) {
            const std::filesystem::path entry = folder / candidate_id;
            std::filesystem::file_status status;
            if (!inspect_symlink_status(entry, status, out_error_message)) {
                return false;
            }

            if (status.type() != std::filesystem::file_type::not_found) {
                out_taken = true;
                return true;
            }
        }

        return true;
    }

    // Creates a unique owner-only subdirectory under char_dir named <base_id>[-<seq>], passing over
    // names already used in existing_folders.
    bool reserve_unique_private_directory(const std::filesystem::path& char_dir,
        const std::vector<std::filesystem::path>& existing_folders,
        std::string_view normalized_name, std::string_view base_id,
        std::filesystem::path& out_dir, std::string& out_id, std::string& out_error_message)
    {
        for (int sequence = 1; sequence <= MAX_BUNDLE_SEQUENCE; ++sequence) {
            std::string candidate_id(base_id);
            if (sequence > 1) {
                const std::string sequence_text = std::to_string(sequence);
                candidate_id += "-" + sequence_text;
            }

            bool is_taken = false;
            if (!is_bundle_id_taken(existing_folders, candidate_id, is_taken, out_error_message)) {
                return false;
            }

            if (is_taken) {
                continue;
            }

            std::filesystem::path candidate_dir = char_dir / candidate_id;
            std::error_code create_error;
            const bool created = std::filesystem::create_directory(candidate_dir, create_error);
            if (created && !create_error) {
                std::error_code perm_error;
                std::filesystem::permissions(
                    candidate_dir, std::filesystem::perms::owner_all,
                    std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow,
                    perm_error);
                if (perm_error) {
                    const std::string candidate_text = candidate_dir.string();
                    const std::string perm_error_text = perm_error.message();
                    out_error_message = "Failed to restrict permissions on legacy archive directory '" + candidate_text + "': " + perm_error_text;
                    remove_empty_directory_best_effort(candidate_dir, &out_error_message);
                    return false;
                }

                out_dir = std::move(candidate_dir);
                out_id = std::move(candidate_id);
                out_error_message.clear();
                return true;
            }

            if (create_error && create_error != std::errc::file_exists) {
                const std::string candidate_text = candidate_dir.string();
                const std::string create_error_text = create_error.message();
                out_error_message = "Failed to reserve legacy archive directory '" + candidate_text + "': " + create_error_text;
                return false;
            }
        }

        const std::string name_text(normalized_name);
        out_error_message = "Exhausted archive directory sequence numbers for character '" + name_text + "'.";
        return false;
    }

} // namespace

std::string encode_portable_segment(std::string_view segment)
{
    if (segment.empty()) {
        return "";
    }

    bool needs_prefix = starts_with_portable_prefix(segment);
    if (!needs_prefix) {
        const std::optional<std::string_view> device = keys::reserved_device_name(segment);
        needs_prefix = device.has_value();
    }

    if (needs_prefix) {
        std::string encoded(PORTABLE_PREFIX);
        encoded += segment;
        return encoded;
    }

    return std::string(segment);
}

std::string decode_portable_segment(std::string_view encoded_segment)
{
    if (starts_with_portable_prefix(encoded_segment)) {
        const std::string_view remainder = encoded_segment.substr(PORTABLE_PREFIX.size());
        return std::string(remainder);
    }

    return std::string(encoded_segment);
}

std::filesystem::path character_archive_directory(
    const std::filesystem::path& root_directory, std::string_view character_name)
{
    const std::string normalized_name = keys::normalize(character_name);
    const std::string_view bucket = keys::player_folder(normalized_name);
    const std::string encoded_name = encode_portable_segment(normalized_name);
    return root_directory / ARCHIVE_ROOT_NAME / bucket / encoded_name;
}

bool reserve_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, long migrated_at, long idnum,
    ReservedBundle& out_reserved, std::string& out_error_message)
{
    out_reserved = ReservedBundle { };
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        out_error_message = "Invalid character name for legacy archive.";
        return false;
    }

    std::vector<std::filesystem::path> existing_folders;
    if (!find_character_folders(root_directory, normalized_name, existing_folders, out_error_message)) {
        return false;
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    const std::string encoded_name = encode_portable_segment(normalized_name);
    std::filesystem::path char_dir;
    if (!ensure_archive_path_private(root_directory, bucket, encoded_name, char_dir, out_error_message)) {
        return false;
    }

    const long safe_timestamp = std::max(0L, migrated_at);
    const long safe_idnum = std::max(0L, idnum);
    const std::string timestamp_text = std::to_string(safe_timestamp);
    const std::string idnum_text = std::to_string(safe_idnum);
    const std::string base_id = timestamp_text + "-" + idnum_text;

    std::filesystem::path bundle_dir;
    std::string bundle_id;
    if (!reserve_unique_private_directory(char_dir, existing_folders, normalized_name, base_id, bundle_dir, bundle_id, out_error_message)) {
        return false;
    }

    const std::filesystem::path players_subdir = bundle_dir / "players";
    if (!create_directory_private(players_subdir, out_error_message)) {
        remove_empty_directory_best_effort(bundle_dir, &out_error_message);
        return false;
    }

    out_reserved.bundle_dir = std::move(bundle_dir);
    out_reserved.bundle_id = std::move(bundle_id);
    out_reserved.character_name = normalized_name;
    out_reserved.active = true;
    out_error_message.clear();
    return true;
}

void release_reserved_bundle(ReservedBundle& in_out_reserved,
    std::string* out_error_message)
{
    if (!in_out_reserved.active) {
        return;
    }

    cleanup_empty_bundle_tree(in_out_reserved.bundle_dir, out_error_message);
    const std::filesystem::path char_dir = in_out_reserved.bundle_dir.parent_path();
    remove_empty_directory_best_effort(char_dir, out_error_message);
    in_out_reserved.active = false;
}

bool archive_files(ReservedBundle& in_out_reserved, const LegacyFileSet& sources,
    ArchivedBundle& out_archived, std::string& out_error_message)
{
    out_archived = ArchivedBundle { };
    if (!in_out_reserved.active || in_out_reserved.bundle_dir.empty()) {
        out_error_message = "Archive bundle is not reserved.";
        return false;
    }

    std::vector<ArchivedFile> moved;
    out_error_message.clear();
    bool ok = archive_one_file(sources.player_file, in_out_reserved.bundle_dir, "players", "legacy player file", FileRequirement::REQUIRED, moved, out_error_message);
    if (ok) {
        ok = archive_one_file(sources.stale_flat_player_file, in_out_reserved.bundle_dir, "players", "stale legacy player file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (ok) {
        ok = archive_one_file(sources.object_file, in_out_reserved.bundle_dir, "plrobjs", "legacy object file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (ok) {
        ok = archive_one_file(sources.exploits_file, in_out_reserved.bundle_dir, "exploits", "legacy exploit file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (!ok) {
        ArchivedBundle partial { in_out_reserved.bundle_dir, in_out_reserved.bundle_id, std::move(moved) };
        std::string rollback_error;
        if (!rollback_archived_bundle(partial, rollback_error)) {
            append_error(out_error_message, "Rollback also failed: " + rollback_error);
            out_archived = std::move(partial);
        } else if (!rollback_error.empty()) {
            append_error(out_error_message, "Rollback cleanup warning: " + rollback_error);
        }

        in_out_reserved.active = false;
        return false;
    }

    out_archived.bundle_dir = in_out_reserved.bundle_dir;
    out_archived.bundle_id = in_out_reserved.bundle_id;
    out_archived.moved_files = std::move(moved);
    in_out_reserved.active = false;
    return true;
}

bool archive_remaining_files_into_bundle(
    const std::filesystem::path& bundle_dir, std::string_view bundle_id,
    const LegacyFileSet& sources, ArchivedBundle& out_archived,
    std::string& out_error_message)
{
    out_archived = ArchivedBundle { };
    out_error_message.clear();
    if (bundle_dir.empty()) {
        out_error_message = "Existing archive bundle path is empty.";
        return false;
    }

    std::filesystem::file_status bundle_status;
    if (!inspect_symlink_status(bundle_dir, bundle_status, out_error_message)) {
        return false;
    }

    if (bundle_status.type() != std::filesystem::file_type::directory) {
        const std::string bundle_text = bundle_dir.string();
        const std::string safe_bundle = sanitize_diagnostic_text(bundle_text);
        out_error_message = "Existing archive bundle '" + safe_bundle + "' is not a regular directory.";
        return false;
    }

    for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
        const std::filesystem::path subdir_path = bundle_dir / subdir;
        std::filesystem::file_status subdir_status;
        if (!inspect_symlink_status(subdir_path, subdir_status, out_error_message)) {
            return false;
        }

        if (subdir_status.type() != std::filesystem::file_type::not_found
            && subdir_status.type() != std::filesystem::file_type::directory) {
            const std::string safe_subdir = sanitize_diagnostic_text(subdir);
            out_error_message = "Existing archive subdirectory '" + safe_subdir + "' is not a regular directory.";
            return false;
        }
    }

    std::vector<ArchivedFile> moved;
    bool ok = archive_one_file(sources.player_file, bundle_dir, "players", "legacy player file", FileRequirement::REQUIRED, moved, out_error_message);
    if (ok) {
        ok = archive_one_file(sources.stale_flat_player_file, bundle_dir, "players", "stale legacy player file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (ok) {
        ok = archive_one_file(sources.object_file, bundle_dir, "plrobjs", "legacy object file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (ok) {
        ok = archive_one_file(sources.exploits_file, bundle_dir, "exploits", "legacy exploit file", FileRequirement::OPTIONAL, moved, out_error_message);
    }

    if (!ok) {
        // Roll back only files moved by this call; leave previously stuck files in bundle_dir intact.
        std::string rollback_error;
        std::vector<ArchivedFile> remaining_moved;
        remaining_moved.reserve(moved.size());
        for (auto iterator = moved.rbegin(); iterator != moved.rend(); ++iterator) {
            std::string move_error;
            if (!move_file_preserving_metadata(iterator->archived_path, iterator->original_path, move_error)) {
                append_error(rollback_error, move_error);
                remaining_moved.push_back(*iterator);
            } else if (!move_error.empty()) {
                append_error(out_error_message, move_error);
            }
        }

        if (!remaining_moved.empty()) {
            std::reverse(remaining_moved.begin(), remaining_moved.end());
            out_archived.bundle_dir = bundle_dir;
            out_archived.bundle_id = std::string(bundle_id);
            out_archived.moved_files = std::move(remaining_moved);
            append_error(out_error_message, "Rollback also failed: " + rollback_error);
        }

        return false;
    }

    out_archived.bundle_dir = bundle_dir;
    out_archived.bundle_id = std::string(bundle_id);
    out_archived.moved_files = std::move(moved);
    return true;
}

bool rollback_archived_bundle(ArchivedBundle& in_out_archived, std::string& out_error_message)
{
    std::vector<ArchivedFile> unrestored;
    std::string metadata_warnings;
    out_error_message.clear();
    for (auto iterator = in_out_archived.moved_files.rbegin(); iterator != in_out_archived.moved_files.rend(); ++iterator) {
        std::string move_error;
        if (!move_file_preserving_metadata(iterator->archived_path, iterator->original_path, move_error)) {
            unrestored.push_back(*iterator);
            append_error(out_error_message, move_error);
        } else if (!move_error.empty()) {
            append_error(metadata_warnings, move_error);
        }
    }

    if (unrestored.empty()) {
        in_out_archived.moved_files.clear();
        append_error(out_error_message, metadata_warnings);
        cleanup_empty_bundle_tree(in_out_archived.bundle_dir, &out_error_message);
        return true;
    }

    append_error(out_error_message, metadata_warnings);
    std::reverse(unrestored.begin(), unrestored.end());
    in_out_archived.moved_files = std::move(unrestored);
    return false;
}

bool list_bundles(const std::filesystem::path& root_directory,
    std::string_view character_name, std::vector<BundleSummary>& out_bundles,
    std::string& out_error_message)
{
    out_bundles.clear();
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        out_error_message = "Invalid character name for legacy archive.";
        return false;
    }

    std::vector<std::filesystem::path> folders;
    if (!find_character_folders(root_directory, normalized_name, folders, out_error_message)) {
        return false;
    }

    for (const std::filesystem::path& folder : folders) {
        if (!append_bundles_in(folder, out_bundles, out_error_message)) {
            return false;
        }
    }

    std::sort(out_bundles.begin(), out_bundles.end(),
        [](const BundleSummary& left, const BundleSummary& right) -> bool {
            const ParsedBundleId left_parsed = parse_bundle_id(left.bundle_id);
            const ParsedBundleId right_parsed = parse_bundle_id(right.bundle_id);
            if (left_parsed.valid != right_parsed.valid) {
                return left_parsed.valid;
            }

            if (left_parsed.valid) {
                if (left_parsed.migrated_at != right_parsed.migrated_at) {
                    return left_parsed.migrated_at < right_parsed.migrated_at;
                }

                if (left_parsed.idnum != right_parsed.idnum) {
                    return left_parsed.idnum < right_parsed.idnum;
                }

                if (left_parsed.sequence != right_parsed.sequence) {
                    return left_parsed.sequence < right_parsed.sequence;
                }

                if (left.bundle_id != right.bundle_id) {
                    return left.bundle_id < right.bundle_id;
                }

                return left.bundle_dir < right.bundle_dir;
            }

            return left.bundle_id < right.bundle_id;
        });

    out_error_message.clear();
    return true;
}

bool restore_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, std::string_view bundle_id,
    RestoreResult& out_result, std::string& out_error_message)
{
    out_result = RestoreResult { };
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        out_error_message = "Invalid character name for legacy restore.";
        return false;
    }

    if (!is_safe_single_segment(bundle_id)) {
        out_error_message = "Invalid archive bundle identifier.";
        return false;
    }

    const ParsedBundleId parsed_bundle_id = parse_bundle_id(bundle_id);
    if (!parsed_bundle_id.valid) {
        out_error_message = "Invalid archive bundle identifier.";
        return false;
    }

    std::vector<std::filesystem::path> folders;
    if (!find_character_folders(root_directory, normalized_name, folders, out_error_message)) {
        return false;
    }

    std::filesystem::path bundle_dir;
    for (const std::filesystem::path& folder : folders) {
        std::filesystem::path candidate_dir = folder / bundle_id;
        std::filesystem::file_status candidate_status;
        if (!inspect_symlink_status(candidate_dir, candidate_status, out_error_message)) {
            return false;
        }

        if (candidate_status.type() != std::filesystem::file_type::directory) {
            continue;
        }

        if (!bundle_dir.empty()) {
            const std::string bundle_id_text(bundle_id);
            const std::string first_text = bundle_dir.string();
            const std::string second_text = candidate_dir.string();
            out_error_message = "Archive bundle '" + bundle_id_text + "' exists twice, as '" + first_text
                + "' and '" + second_text + "'; move one aside to restore the other.";
            return false;
        }

        bundle_dir = std::move(candidate_dir);
    }

    if (bundle_dir.empty()) {
        const std::string bundle_id_text(bundle_id);
        out_error_message = "Archive bundle '" + bundle_id_text + "' was not found for character '" + normalized_name + "'.";
        return false;
    }

    std::vector<std::string> relative_files;
    if (!collect_bundle_files(bundle_dir, relative_files, out_error_message)) {
        return false;
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> planned_copies;
    planned_copies.reserve(relative_files.size());
    std::unordered_set<std::string> seen_destinations;
    bool has_player_file = false;

    for (const std::string& relative_file : relative_files) {
        const std::string_view relative_view(relative_file);
        const std::size_t slash_pos = relative_view.find('/');
        if (slash_pos == std::string_view::npos) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_relative = sanitize_diagnostic_text(relative_file);
            out_error_message = "Archive bundle '" + bundle_id_text + "' contains a malformed relative entry '" + safe_relative + "'.";
            return false;
        }

        const std::string_view subdir = relative_view.substr(0, slash_pos);
        const std::string_view encoded_basename = relative_view.substr(slash_pos + 1);
        const std::string decoded_basename = decode_portable_segment(encoded_basename);
        if (!is_safe_single_segment(decoded_basename)) {
            const std::string bundle_id_text(bundle_id);
            out_error_message = "Archive bundle '" + bundle_id_text + "' contains an unsafe filename.";
            return false;
        }

        if (!is_expected_archived_filename(subdir, decoded_basename, normalized_name)) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_relative = sanitize_diagnostic_text(relative_file);
            out_error_message = "Archive bundle '" + bundle_id_text + "' contains unexpected file '" + safe_relative + "' for character '" + normalized_name + "'.";
            return false;
        }

        const std::filesystem::path destination = root_directory / subdir / bucket / decoded_basename;
        const std::string destination_key = destination.string();
        const auto [inserted_iterator, inserted] = seen_destinations.insert(destination_key);
        if (!inserted) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_destination = sanitize_diagnostic_text(destination_key);
            out_error_message = "Archive bundle '" + bundle_id_text + "' contains duplicate destination '" + safe_destination + "'.";
            return false;
        }

        if (subdir == "players") {
            has_player_file = true;
        }

        std::filesystem::path source = bundle_dir / subdir / encoded_basename;
        planned_copies.emplace_back(std::move(source), destination);
    }

    if (!has_player_file) {
        const std::string bundle_id_text(bundle_id);
        out_error_message = "Archive bundle '" + bundle_id_text + "' does not contain a player file.";
        return false;
    }

    // Reject symlinked live top-level and bucket directories (players, plrobjs, exploits) before writing.
    for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
        const std::filesystem::path subdir_path = root_directory / subdir;
        std::filesystem::file_status subdir_status;
        if (!inspect_symlink_status(subdir_path, subdir_status, out_error_message)) {
            return false;
        }

        if (subdir_status.type() != std::filesystem::file_type::not_found
            && subdir_status.type() != std::filesystem::file_type::directory) {
            const std::string subdir_text = subdir_path.string();
            out_error_message = "Live directory '" + subdir_text + "' is not a regular directory.";
            return false;
        }

        if (subdir_status.type() == std::filesystem::file_type::directory) {
            const std::filesystem::path bucket_path = subdir_path / bucket;
            std::filesystem::file_status bucket_status;
            if (!inspect_symlink_status(bucket_path, bucket_status, out_error_message)) {
                return false;
            }

            if (bucket_status.type() != std::filesystem::file_type::not_found
                && bucket_status.type() != std::filesystem::file_type::directory) {
                const std::string bucket_text = bucket_path.string();
                out_error_message = "Live bucket directory '" + bucket_text + "' is not a regular directory.";
                return false;
            }
        }
    }

    const std::filesystem::path players_bucket_dir = root_directory / "players" / bucket;
    if (live_player_file_exists(players_bucket_dir, normalized_name, out_error_message)) {
        return false;
    }

    for (const auto& [source, destination] : planned_copies) {
        std::filesystem::file_status destination_status;
        if (!inspect_symlink_status(destination, destination_status, out_error_message)) {
            return false;
        }

        if (destination_status.type() != std::filesystem::file_type::not_found) {
            const std::string destination_text = destination.string();
            out_error_message = "Refusing to restore: destination file '" + destination_text
                + "' already exists. It may be left over from a save after the conversion; move it aside to restore.";
            return false;
        }
    }

    std::vector<std::filesystem::path> written;
    written.reserve(planned_copies.size());
    std::string metadata_warnings;
    const auto rollback_written = [&written, &out_error_message]() -> void {
        for (auto iterator = written.rbegin(); iterator != written.rend(); ++iterator) {
            std::error_code remove_error;
            std::filesystem::remove(*iterator, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                const std::string path_text = iterator->string();
                const std::string remove_error_text = remove_error.message();
                append_error(out_error_message,
                    "Rollback failed for '" + path_text + "': " + remove_error_text);
            }
        }
    };

    for (const auto& [source, destination] : planned_copies) {
        const std::filesystem::path bucket_directory = destination.parent_path();
        const std::filesystem::path store_directory = bucket_directory.parent_path();
        if (!store_directory.empty() && store_directory != root_directory) {
            if (!create_directory_private(store_directory, out_error_message)) {
                rollback_written();
                return false;
            }
        }

        if (!bucket_directory.empty()) {
            if (!create_directory_private(bucket_directory, out_error_message)) {
                rollback_written();
                return false;
            }
        }

        std::string copy_message;
        if (!copy_file_private_preserving_mtime(source, destination, copy_message)) {
            out_error_message = copy_message;
            rollback_written();
            return false;
        }

        append_error(metadata_warnings, copy_message);
        written.push_back(destination);
    }

    out_result.bundle_id = std::string(bundle_id);
    out_result.restored_files = std::move(written);
    out_error_message = std::move(metadata_warnings);
    return true;
}

bool backup_replaced_account_files(const std::filesystem::path& root_directory,
    std::string_view character_name, long backed_up_at, long idnum,
    const std::vector<std::filesystem::path>& source_files,
    AccountBackupResult& out_result, std::string& out_error_message)
{
    out_result = AccountBackupResult { };
    out_error_message.clear();

    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        out_error_message = "Invalid character name for account backup.";
        return false;
    }

    std::vector<std::pair<std::filesystem::path, std::string>> files_to_copy;
    files_to_copy.reserve(source_files.size());
    std::unordered_set<std::string> seen_encoded_names;
    for (const std::filesystem::path& source : source_files) {
        if (source.empty()) {
            continue;
        }

        const std::filesystem::path filename = source.filename();
        const std::string filename_text = filename.string();
        std::filesystem::file_status status;
        std::string inspect_error;
        if (!inspect_symlink_status(source, status, inspect_error)) {
            out_error_message = "Failed to inspect account file '" + filename_text + "'.";
            return false;
        }

        if (status.type() == std::filesystem::file_type::not_found) {
            continue;
        }

        if (status.type() != std::filesystem::file_type::regular) {
            out_error_message = "Account file '" + filename_text + "' is not a regular file.";
            return false;
        }

        if (!is_safe_single_segment(filename_text)) {
            out_error_message = "Account file '" + filename_text + "' has an unsafe filename.";
            return false;
        }

        std::string encoded_name = encode_portable_segment(filename_text);
        const auto [inserted_iterator, inserted] = seen_encoded_names.insert(encoded_name);
        if (!inserted) {
            out_error_message = "Duplicate account backup filename '" + encoded_name + "'.";
            return false;
        }

        files_to_copy.emplace_back(source, std::move(encoded_name));
    }

    if (files_to_copy.empty()) {
        return true;
    }

    std::vector<std::filesystem::path> existing_folders;
    if (!find_character_folders(root_directory, normalized_name, existing_folders, out_error_message)) {
        return false;
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    const std::string encoded_character = encode_portable_segment(normalized_name);
    std::filesystem::path char_dir;
    if (!ensure_archive_path_private(root_directory, bucket, encoded_character, char_dir, out_error_message)) {
        return false;
    }

    const long safe_timestamp = std::max(0L, backed_up_at);
    const long safe_idnum = std::max(0L, idnum);
    const std::string timestamp_text = std::to_string(safe_timestamp);
    const std::string idnum_text = std::to_string(safe_idnum);
    const std::string base_id = std::string(REPLACED_ACCOUNT_PREFIX)
        + timestamp_text + "-" + idnum_text;

    std::filesystem::path backup_dir;
    std::string backup_id;
    if (!reserve_unique_private_directory(char_dir, existing_folders, normalized_name, base_id, backup_dir, backup_id, out_error_message)) {
        return false;
    }

    std::vector<std::filesystem::path> copied;
    copied.reserve(files_to_copy.size());
    std::string metadata_warnings;
    const auto rollback_copied = [&copied, &backup_dir, &out_error_message]() -> void {
        for (auto iterator = copied.rbegin(); iterator != copied.rend(); ++iterator) {
            std::error_code remove_error;
            std::filesystem::remove(*iterator, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                const std::string path_text = iterator->string();
                const std::string remove_error_text = remove_error.message();
                append_error(out_error_message,
                    "Backup rollback failed for '" + path_text + "': " + remove_error_text);
            }
        }
        remove_empty_directory_best_effort(backup_dir, &out_error_message);
    };

    for (const auto& [source, encoded_name] : files_to_copy) {
        const std::filesystem::path source_filename = source.filename();
        const std::string source_filename_text = source_filename.string();
        const std::filesystem::path destination = backup_dir / encoded_name;
        std::string copy_message;
        if (!copy_file_private_preserving_mtime(source, destination, copy_message)) {
            out_error_message = "Failed to copy account file '" + source_filename_text + "'.";
            rollback_copied();
            return false;
        }

        append_error(metadata_warnings, copy_message);
        copied.push_back(destination);
    }

    out_result.backup_id = std::move(backup_id);
    out_result.backup_dir = std::move(backup_dir);
    out_result.backed_up_files = std::move(copied);
    out_error_message = std::move(metadata_warnings);
    return true;
}

bool discard_account_backup(AccountBackupResult& in_out_backup, std::string& out_error_message)
{
    out_error_message.clear();
    if (in_out_backup.backup_dir.empty()) {
        return true;
    }

    for (const std::filesystem::path& backup_copy : in_out_backup.backed_up_files) {
        std::error_code remove_error;
        std::filesystem::remove(backup_copy, remove_error);
        if (remove_error) {
            const std::string path_text = backup_copy.string();
            const std::string remove_error_text = remove_error.message();
            append_error(out_error_message, "Failed to remove '" + path_text + "': " + remove_error_text);
        }
    }

    // A plain remove fails on a folder that still holds anything, so stray entries are reported.
    std::error_code directory_error;
    std::filesystem::remove(in_out_backup.backup_dir, directory_error);
    if (directory_error) {
        const std::string directory_text = in_out_backup.backup_dir.string();
        const std::string directory_error_text = directory_error.message();
        append_error(out_error_message, "Failed to remove '" + directory_text + "': " + directory_error_text);
    }

    if (!out_error_message.empty()) {
        return false;
    }

    in_out_backup = AccountBackupResult { };
    return true;
}

} // namespace legacy_archive
