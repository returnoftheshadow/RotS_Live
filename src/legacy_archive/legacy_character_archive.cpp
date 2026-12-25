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
#include <tuple>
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
    // Ends the hidden name a restored file has until all its bytes are copied.
    constexpr std::string_view RESTORE_PENDING_SUFFIX = ".restore-pending";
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

    // Newly reserved write-once directory and its unique identifier.
    struct ReservedDirectory {
        // Full path to the newly created directory.
        std::filesystem::path dir;
        // Unique directory basename (<base_id>[-<seq>]).
        std::string id;
    };

    // Builds an ArchiveFailure with no unrestored files.
    ArchiveFailure make_failure(ArchiveError code, std::string message)
    {
        return ArchiveFailure { code, std::move(message), { } };
    }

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
    std::optional<std::uint64_t> parse_uint64(std::string_view text)
    {
        if (text.empty()) {
            return std::nullopt;
        }

        std::uint64_t value = 0;
        const char* const end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc() || parsed.ptr != end) {
            return std::nullopt;
        }

        return value;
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

        const std::optional<std::uint64_t> parsed_timestamp = parse_uint64(timestamp_part);
        if (!parsed_timestamp) {
            return parsed;
        }

        const std::optional<std::uint64_t> parsed_idnum = parse_uint64(idnum_part);
        if (!parsed_idnum) {
            return parsed;
        }

        if (second_dash != std::string_view::npos && sequence_part.empty()) {
            return parsed;
        }

        if (!sequence_part.empty()) {
            const std::optional<std::uint64_t> parsed_sequence = parse_uint64(sequence_part);
            if (!parsed_sequence || *parsed_sequence == 0) {
                return parsed;
            }
            parsed.sequence = *parsed_sequence;
        }

        parsed.migrated_at = *parsed_timestamp;
        parsed.idnum = *parsed_idnum;
        parsed.valid = true;
        return parsed;
    }

    // Returns non-following symlink_status of path, treating missing entries as file_type::not_found.
    ArchiveOutcome<std::filesystem::file_status> inspect_symlink_status(
        const std::filesystem::path& path)
    {
        std::error_code error;
        const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            const std::string path_text = path.string();
            const std::string error_text = error.message();
            return ArchiveOutcome<std::filesystem::file_status>::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to inspect '" + path_text + "': " + error_text));
        }

        if (error == std::errc::no_such_file_or_directory) {
            return ArchiveOutcome<std::filesystem::file_status>::success(
                std::filesystem::file_status(std::filesystem::file_type::not_found));
        }

        return ArchiveOutcome<std::filesystem::file_status>::success(status);
    }

    // Creates a single directory with owner-only permissions without following symlinks.
    ArchiveStatus create_directory_private(const std::filesystem::path& directory)
    {
        const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(directory);
        if (!status) {
            return ArchiveStatus::failure(*status.error());
        }

        if (status.value()->type() == std::filesystem::file_type::directory) {
            return ArchiveStatus::success({ });
        }

        if (status.value()->type() != std::filesystem::file_type::not_found) {
            const std::string directory_text = directory.string();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Path '" + directory_text + "' exists and is not a directory."));
        }

        std::error_code create_error;
        const bool created = std::filesystem::create_directory(directory, create_error);
        if (create_error && create_error != std::errc::file_exists) {
            const std::string directory_text = directory.string();
            const std::string create_error_text = create_error.message();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to create directory '" + directory_text + "': " + create_error_text));
        }

        if (!created) {
            const ArchiveOutcome<std::filesystem::file_status> recheck_status
                = inspect_symlink_status(directory);
            if (!recheck_status) {
                return ArchiveStatus::failure(*recheck_status.error());
            }

            if (recheck_status.value()->type() != std::filesystem::file_type::directory) {
                const std::string directory_text = directory.string();
                return ArchiveStatus::failure(make_failure(
                    ArchiveError::UNSAFE_PATH,
                    "Path '" + directory_text + "' exists and is not a directory."));
            }

            return ArchiveStatus::success({ });
        }

        std::error_code perm_error;
        std::filesystem::permissions(
            directory, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow,
            perm_error);
        if (perm_error) {
            std::error_code remove_error;
            std::filesystem::remove(directory, remove_error);
            const std::string directory_text = directory.string();
            const std::string perm_error_text = perm_error.message();
            std::string message = "Failed to restrict permissions on '" + directory_text + "': " + perm_error_text;
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                const std::string remove_error_text = remove_error.message();
                append_error(message,
                    "Also failed to remove newly created directory: " + remove_error_text);
            }

            return ArchiveStatus::failure(make_failure(ArchiveError::IO_FAILURE, std::move(message)));
        }

        return ArchiveStatus::success({ });
    }

    // Appends <root>/legacy_archive/<bucket>/<folder_name> to out_folders when it exists.
    // Fails if the folder or any ancestor under root_directory is a symlink or not a directory.
    ArchiveStatus append_existing_folder(const std::filesystem::path& root_directory,
        std::string_view bucket, std::string_view folder_name,
        std::vector<std::filesystem::path>& out_folders)
    {
        std::filesystem::path current = root_directory;
        const std::array<std::string_view, 3> parts = { ARCHIVE_ROOT_NAME, bucket, folder_name };
        for (const std::string_view part : parts) {
            current /= part;
            const ArchiveOutcome<std::filesystem::file_status> status
                = inspect_symlink_status(current);
            if (!status) {
                return ArchiveStatus::failure(*status.error());
            }

            if (status.value()->type() == std::filesystem::file_type::not_found) {
                return ArchiveStatus::success({ });
            }

            if (status.value()->type() != std::filesystem::file_type::directory) {
                const std::string current_text = current.string();
                return ArchiveStatus::failure(make_failure(
                    ArchiveError::UNSAFE_PATH,
                    "Archive path '" + current_text + "' is not a regular directory."));
            }
        }

        out_folders.push_back(std::move(current));
        return ArchiveStatus::success({ });
    }

    // Returns existing archive directories for normalized_name (unescaped folder first when
    // applicable, then the encoded folder).
    ArchiveOutcome<std::vector<std::filesystem::path>> find_character_folders(
        const std::filesystem::path& root_directory, std::string_view normalized_name)
    {
        std::vector<std::filesystem::path> folders;
        const std::string_view bucket = keys::player_folder(normalized_name);
        const bool check_unescaped = may_be_stored_unescaped(normalized_name);
        if (check_unescaped) {
            const ArchiveStatus status
                = append_existing_folder(root_directory, bucket, normalized_name, folders);
            if (!status) {
                return ArchiveOutcome<std::vector<std::filesystem::path>>::failure(*status.error());
            }
        }

        const std::string encoded_name = encode_portable_segment(normalized_name);
        const ArchiveStatus encoded_status
            = append_existing_folder(root_directory, bucket, encoded_name, folders);
        if (!encoded_status) {
            return ArchiveOutcome<std::vector<std::filesystem::path>>::failure(*encoded_status.error());
        }

        return ArchiveOutcome<std::vector<std::filesystem::path>>::success(std::move(folders));
    }

    // Ensures <root>/legacy_archive/<bucket>/<encoded_name> exists without following symlinks.
    ArchiveOutcome<std::filesystem::path> ensure_archive_path_private(
        const std::filesystem::path& root_directory, std::string_view bucket,
        std::string_view encoded_name)
    {
        const std::filesystem::path archive_root = root_directory / ARCHIVE_ROOT_NAME;
        const ArchiveStatus root_status = create_directory_private(archive_root);
        if (!root_status) {
            return ArchiveOutcome<std::filesystem::path>::failure(*root_status.error());
        }

        const std::filesystem::path bucket_dir = archive_root / bucket;
        const ArchiveStatus bucket_status = create_directory_private(bucket_dir);
        if (!bucket_status) {
            return ArchiveOutcome<std::filesystem::path>::failure(*bucket_status.error());
        }

        std::filesystem::path char_dir = bucket_dir / encoded_name;
        const ArchiveStatus char_status = create_directory_private(char_dir);
        if (!char_status) {
            return ArchiveOutcome<std::filesystem::path>::failure(*char_status.error());
        }

        return ArchiveOutcome<std::filesystem::path>::success(std::move(char_dir));
    }

    // Removes an empty non-symlink directory; appends unexpected errors to in_out_error_message.
    void remove_empty_directory_best_effort(const std::filesystem::path& directory,
        std::string& in_out_error_message)
    {
        const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(directory);
        if (!status) {
            append_error(in_out_error_message, status.error()->message);
            return;
        }

        if (status.value()->type() != std::filesystem::file_type::directory) {
            return;
        }

        std::error_code error;
        const bool is_empty = std::filesystem::is_empty(directory, error);
        if (error) {
            const std::string directory_text = directory.string();
            const std::string error_text = error.message();
            append_error(in_out_error_message,
                "Failed to check emptiness of '" + directory_text + "': " + error_text);
            return;
        }

        if (!is_empty) {
            return;
        }

        std::filesystem::remove(directory, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            const std::string directory_text = directory.string();
            const std::string error_text = error.message();
            append_error(in_out_error_message,
                "Failed to remove empty directory '" + directory_text + "': " + error_text);
        }
    }

    // Removes empty archive subdirectories and the bundle directory itself; appends unexpected
    // errors to in_out_error_message.
    void cleanup_empty_bundle_tree(const std::filesystem::path& bundle_dir,
        std::string& in_out_error_message)
    {
        for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
            const std::filesystem::path subdir_path = bundle_dir / subdir;
            remove_empty_directory_best_effort(subdir_path, in_out_error_message);
        }

        remove_empty_directory_best_effort(bundle_dir, in_out_error_message);
    }

    // Copies source to destination with owner-only permissions and preserves mtime when possible.
    // Returns any non-fatal permission or timestamp warning string on success.
    ArchiveOutcome<std::string> copy_file_private_preserving_mtime(
        const std::filesystem::path& source, const std::filesystem::path& destination)
    {
        std::error_code time_error;
        const std::filesystem::file_time_type original_mtime
            = std::filesystem::last_write_time(source, time_error);
        if (time_error) {
            const std::string source_text = source.string();
            const std::string time_error_text = time_error.message();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to read timestamp of '" + source_text + "': " + time_error_text));
        }

        std::error_code copy_error;
        const bool copied = std::filesystem::copy_file(
            source, destination, std::filesystem::copy_options::none, copy_error);
        if (!copied || copy_error) {
            const std::string source_text = source.string();
            const std::string destination_text = destination.string();
            const std::string copy_error_text = copy_error.message();
            std::string message
                = "Failed to copy '" + source_text + "' to '" + destination_text + "': " + copy_error_text;
            ArchiveError code = ArchiveError::IO_FAILURE;
            if (copy_error == std::errc::file_exists) {
                code = ArchiveError::CONFLICT;
            } else if (copy_error) {
                // Never remove a pre-existing destination if copy_file refused to overwrite it.
                std::error_code cleanup_error;
                std::filesystem::remove(destination, cleanup_error);
                if (cleanup_error && cleanup_error != std::errc::no_such_file_or_directory) {
                    const std::string cleanup_error_text = cleanup_error.message();
                    append_error(message,
                        "Partial destination cleanup failed for '" + destination_text + "': " + cleanup_error_text);
                }
            }

            return ArchiveOutcome<std::string>::failure(make_failure(code, std::move(message)));
        }

        std::string warning;
        std::error_code perm_error;
        const std::filesystem::perms owner_rw
            = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
        std::filesystem::permissions(
            destination, owner_rw,
            std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow,
            perm_error);
        if (perm_error) {
            const std::string destination_text = destination.string();
            const std::string perm_error_text = perm_error.message();
            append_error(warning,
                "Failed to restrict permissions on '" + destination_text + "': " + perm_error_text);
        }

        std::error_code set_time_error;
        std::filesystem::last_write_time(destination, original_mtime, set_time_error);
        if (set_time_error) {
            const std::string destination_text = destination.string();
            const std::string set_time_error_text = set_time_error.message();
            append_error(warning,
                "Failed to preserve timestamp on '" + destination_text + "': " + set_time_error_text);
        }

        return ArchiveOutcome<std::string>::success(std::move(warning));
    }

    // Copies source to destination, which must not exist, so that destination is never seen with only
    // part of its bytes. Returns any non-fatal metadata warning. A failure leaves neither
    // destination nor the temporary copy. Refuses, leaving it alone, whatever already has the
    // temporary copy's name.
    ArchiveOutcome<std::string> copy_file_complete(
        const std::filesystem::path& source, const std::filesystem::path& destination)
    {
        const std::filesystem::path filename = destination.filename();
        const std::string unfinished_name
            = "." + filename.string() + std::string(RESTORE_PENDING_SUFFIX);
        const std::filesystem::path unfinished = destination.parent_path() / unfinished_name;
        // On some systems copy_file() would write through a link to a file that does not exist.
        const ArchiveOutcome<std::filesystem::file_status> unfinished_status
            = inspect_symlink_status(unfinished);
        if (!unfinished_status) {
            return ArchiveOutcome<std::string>::failure(*unfinished_status.error());
        }

        const std::filesystem::file_type unfinished_type = unfinished_status.value()->type();
        if (unfinished_type == std::filesystem::file_type::regular) {
            const std::string unfinished_text = unfinished.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Refusing to overwrite the unfinished copy '" + unfinished_text + "'."));
        }

        if (unfinished_type != std::filesystem::file_type::not_found) {
            const std::string unfinished_text = unfinished.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Path '" + unfinished_text + "' exists and is not a regular file."));
        }

        ArchiveOutcome<std::string> copied = copy_file_private_preserving_mtime(source, unfinished);
        if (!copied) {
            return copied;
        }

        std::error_code rename_error;
        std::filesystem::rename(unfinished, destination, rename_error);
        if (rename_error) {
            const std::string destination_text = destination.string();
            const std::string rename_error_text = rename_error.message();
            std::string message
                = "Failed to finish the copy '" + destination_text + "': " + rename_error_text;
            std::error_code cleanup_error;
            std::filesystem::remove(unfinished, cleanup_error);
            if (cleanup_error) {
                const std::string unfinished_text = unfinished.string();
                const std::string cleanup_error_text = cleanup_error.message();
                append_error(message, "Cleanup also failed for '" + unfinished_text + "': " + cleanup_error_text);
            }
            return ArchiveOutcome<std::string>::failure(
                make_failure(ArchiveError::IO_FAILURE, std::move(message)));
        }
        return copied;
    }

    // Moves source to destination without overwriting existing files or symlinks, falling back to
    // copy + timestamp + remove on cross-device links. Returns any non-fatal metadata warning.
    ArchiveOutcome<std::string> move_file_preserving_metadata(
        const std::filesystem::path& source, const std::filesystem::path& destination)
    {
        const ArchiveOutcome<std::filesystem::file_status> destination_status
            = inspect_symlink_status(destination);
        if (!destination_status) {
            return ArchiveOutcome<std::string>::failure(*destination_status.error());
        }

        if (destination_status.value()->type() != std::filesystem::file_type::not_found) {
            const std::string destination_text = destination.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Refusing to overwrite existing file '" + destination_text + "'."));
        }

        const std::filesystem::path parent_directory = destination.parent_path();
        if (!parent_directory.empty()) {
            const ArchiveStatus parent_status = create_directory_private(parent_directory);
            if (!parent_status) {
                return ArchiveOutcome<std::string>::failure(*parent_status.error());
            }
        }

        std::error_code error;
        std::filesystem::rename(source, destination, error);
        if (!error) {
            return ArchiveOutcome<std::string>::success("");
        }

        if (error != std::errc::cross_device_link) {
            const std::string source_text = source.string();
            const std::string destination_text = destination.string();
            const std::string error_text = error.message();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to move '" + source_text + "' to '" + destination_text + "': " + error_text));
        }

        const ArchiveOutcome<std::string> copied
            = copy_file_private_preserving_mtime(source, destination);
        if (!copied) {
            return ArchiveOutcome<std::string>::failure(*copied.error());
        }

        std::error_code remove_error;
        std::filesystem::remove(source, remove_error);
        if (remove_error) {
            std::error_code cleanup_error;
            std::filesystem::remove(destination, cleanup_error);
            const std::string source_text = source.string();
            const std::string remove_error_text = remove_error.message();
            std::string message
                = "Failed to remove original file '" + source_text + "' after cross-device copy: " + remove_error_text;
            if (cleanup_error && cleanup_error != std::errc::no_such_file_or_directory) {
                const std::string destination_text = destination.string();
                const std::string cleanup_error_text = cleanup_error.message();
                append_error(message,
                    "Cleanup also failed for '" + destination_text + "': " + cleanup_error_text);
            }

            return ArchiveOutcome<std::string>::failure(
                make_failure(ArchiveError::IO_FAILURE, std::move(message)));
        }

        return ArchiveOutcome<std::string>::success(*copied.value());
    }

    // Fails if folder already holds an unescaped copy of file_name, which would create an
    // ambiguous bundle.
    ArchiveStatus check_no_unescaped_copy(
        const std::filesystem::path& folder, std::string_view file_name)
    {
        if (!may_be_stored_unescaped(file_name)) {
            return ArchiveStatus::success({ });
        }

        const std::filesystem::path unescaped = folder / file_name;
        const ArchiveOutcome<std::filesystem::file_status> status
            = inspect_symlink_status(unescaped);
        if (!status) {
            return ArchiveStatus::failure(*status.error());
        }

        if (status.value()->type() != std::filesystem::file_type::not_found) {
            const std::string unescaped_text = unescaped.string();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::CONFLICT,
                "Refusing to store a second copy of '" + unescaped_text + "'."));
        }

        return ArchiveStatus::success({ });
    }

    // Moves one regular legacy file into bundle_dir/<subdir>/<encoded_basename> and appends the
    // move record to out_moved. Rejects symlinks and non-regular files; returns any non-fatal
    // permission or timestamp warning on success.
    ArchiveOutcome<std::string> archive_one_file(const std::filesystem::path& source,
        const std::filesystem::path& bundle_dir, std::string_view subdirectory,
        std::string_view label, FileRequirement requirement,
        std::vector<ArchivedFile>& out_moved)
    {
        if (source.empty()) {
            if (requirement == FileRequirement::REQUIRED) {
                const std::string label_text(label);
                return ArchiveOutcome<std::string>::failure(make_failure(
                    ArchiveError::INVALID_ARGUMENT,
                    "Failed to retire " + label_text + ": path is empty."));
            }

            return ArchiveOutcome<std::string>::success("");
        }

        const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(source);
        if (!status) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                status.error()->code,
                "Failed to retire " + label_text + " '" + source_text + "': " + status.error()->message));
        }

        if (status.value()->type() == std::filesystem::file_type::not_found) {
            if (requirement == FileRequirement::REQUIRED) {
                const std::string label_text(label);
                const std::string source_text = source.string();
                return ArchiveOutcome<std::string>::failure(make_failure(
                    ArchiveError::NOT_FOUND,
                    "Failed to retire " + label_text + " '" + source_text + "': file does not exist."));
            }

            return ArchiveOutcome<std::string>::success("");
        }

        if (status.value()->type() != std::filesystem::file_type::regular) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Failed to retire " + label_text + " '" + source_text + "': source is not a regular file."));
        }

        const std::filesystem::path filename = source.filename();
        const std::string filename_text = filename.string();
        if (!is_safe_single_segment(filename_text)) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Failed to retire " + label_text + " '" + source_text + "': unsafe filename."));
        }

        const std::string encoded_name = encode_portable_segment(filename_text);
        const std::filesystem::path destination = bundle_dir / subdirectory / encoded_name;
        const std::filesystem::path destination_folder = destination.parent_path();
        const ArchiveStatus unescaped_status
            = check_no_unescaped_copy(destination_folder, filename_text);
        if (!unescaped_status) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                unescaped_status.error()->code,
                "Failed to retire " + label_text + " '" + source_text + "': " + unescaped_status.error()->message));
        }

        const ArchiveOutcome<std::string> moved = move_file_preserving_metadata(source, destination);
        if (!moved) {
            const std::string label_text(label);
            const std::string source_text = source.string();
            return ArchiveOutcome<std::string>::failure(make_failure(
                moved.error()->code,
                "Failed to retire " + label_text + " '" + source_text + "': " + moved.error()->message));
        }

        std::string warning = *moved.value();

        // Clamp moved archive files to owner-only read/write as defense in depth after rename.
        std::error_code perm_error;
        const std::filesystem::perms owner_rw
            = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
        std::filesystem::permissions(
            destination, owner_rw,
            std::filesystem::perm_options::replace | std::filesystem::perm_options::nofollow,
            perm_error);
        if (perm_error) {
            const std::string destination_text = destination.string();
            const std::string perm_error_text = perm_error.message();
            append_error(warning,
                "Failed to restrict permissions on '" + destination_text + "': " + perm_error_text);
        }

        out_moved.push_back({ source, destination });
        return ArchiveOutcome<std::string>::success(std::move(warning));
    }

    // Moves all present legacy files in sources into bundle_dir, appending moved records to
    // out_moved and any non-fatal warnings to in_out_warning.
    ArchiveStatus archive_legacy_file_set(const std::filesystem::path& bundle_dir,
        const LegacyFileSet& sources, std::vector<ArchivedFile>& out_moved,
        std::string& in_out_warning)
    {
        // Pairs one LegacyFileSet path with its destination archive subdirectory and requirement.
        struct PlannedMove {
            // Source file path on disk (may be empty when optional).
            const std::filesystem::path* source = nullptr;
            // Archive subdirectory ("players", "plrobjs", or "exploits").
            std::string_view subdirectory;
            // Human-readable file label used in failure diagnostics.
            std::string_view label;
            // Whether a missing or empty source path fails archiving.
            FileRequirement requirement = FileRequirement::OPTIONAL;
        };

        const std::array<PlannedMove, 4> planned_moves {
            PlannedMove { &sources.player_file, "players", "legacy player file", FileRequirement::REQUIRED },
            PlannedMove { &sources.stale_flat_player_file, "players", "stale legacy player file", FileRequirement::OPTIONAL },
            PlannedMove { &sources.object_file, "plrobjs", "legacy object file", FileRequirement::OPTIONAL },
            PlannedMove { &sources.exploits_file, "exploits", "legacy exploit file", FileRequirement::OPTIONAL }
        };

        for (const PlannedMove& move : planned_moves) {
            const ArchiveOutcome<std::string> moved = archive_one_file(
                *move.source, bundle_dir, move.subdirectory, move.label, move.requirement, out_moved);
            if (!moved) {
                return ArchiveStatus::failure(*moved.error());
            }

            append_error(in_out_warning, *moved.value());
        }

        return ArchiveStatus::success({ });
    }

    // Returns true when decoded_basename belongs to normalized_name under subdirectory.
    bool is_expected_archived_filename(std::string_view subdirectory,
        std::string_view decoded_basename, std::string_view normalized_name)
    {
        if (subdirectory == "players") {
            return decoded_basename == normalized_name
                || keys::is_saved_version(decoded_basename, normalized_name);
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

    // Fails when players/<bucket>/ already holds a flat or versioned file for normalized_name
    // (ASCII case-insensitive for case-insensitive filesystems) or cannot be scanned.
    ArchiveStatus check_no_live_player_file(
        const std::filesystem::path& players_bucket_dir, std::string_view normalized_name)
    {
        const ArchiveOutcome<std::filesystem::file_status> dir_status
            = inspect_symlink_status(players_bucket_dir);
        if (!dir_status) {
            return ArchiveStatus::failure(*dir_status.error());
        }

        if (dir_status.value()->type() == std::filesystem::file_type::not_found) {
            return ArchiveStatus::success({ });
        }

        if (dir_status.value()->type() != std::filesystem::file_type::directory) {
            const std::string dir_text = players_bucket_dir.string();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Path '" + dir_text + "' is not a directory."));
        }

        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(players_bucket_dir, error);
        if (error) {
            const std::string dir_text = players_bucket_dir.string();
            const std::string error_text = error.message();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to open '" + dir_text + "': " + error_text));
        }

        while (iterator != end_iterator) {
            const std::filesystem::path entry_path = iterator->path();
            const std::filesystem::path entry_filename = entry_path.filename();
            const std::string entry_name = entry_filename.string();
            const std::string lower_entry_name = ascii::to_lower_copy(entry_name);
            if (lower_entry_name == normalized_name
                || keys::is_saved_version(lower_entry_name, normalized_name)) {
                const std::string entry_path_text = entry_path.string();
                return ArchiveStatus::failure(make_failure(
                    ArchiveError::CONFLICT,
                    "Refusing to restore: live legacy player file '" + entry_path_text + "' already exists."));
            }

            iterator.increment(error);
            if (error) {
                const std::string dir_text = players_bucket_dir.string();
                const std::string error_text = error.message();
                return ArchiveStatus::failure(make_failure(
                    ArchiveError::IO_FAILURE,
                    "Failed while scanning '" + dir_text + "': " + error_text));
            }
        }

        return ArchiveStatus::success({ });
    }

    // Collects regular non-symlink archived files under bundle_dir/{players,plrobjs,exploits}.
    // Rejects symlinks encountered as subdirectories or files.
    ArchiveOutcome<std::vector<std::string>> collect_bundle_files(
        const std::filesystem::path& bundle_dir)
    {
        std::vector<std::string> relative_files;
        for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
            const std::filesystem::path subdir_path = bundle_dir / subdir;
            const ArchiveOutcome<std::filesystem::file_status> subdir_status
                = inspect_symlink_status(subdir_path);
            if (!subdir_status) {
                return ArchiveOutcome<std::vector<std::string>>::failure(*subdir_status.error());
            }

            if (subdir_status.value()->type() == std::filesystem::file_type::not_found) {
                continue;
            }

            if (subdir_status.value()->type() != std::filesystem::file_type::directory) {
                const std::string subdir_text = subdir_path.string();
                return ArchiveOutcome<std::vector<std::string>>::failure(make_failure(
                    ArchiveError::UNSAFE_PATH,
                    "Archive entry '" + subdir_text + "' is not a regular directory."));
            }

            std::error_code error;
            const std::filesystem::directory_iterator end_iterator;
            std::filesystem::directory_iterator iterator(subdir_path, error);
            if (error) {
                const std::string subdir_text = subdir_path.string();
                const std::string error_text = error.message();
                return ArchiveOutcome<std::vector<std::string>>::failure(make_failure(
                    ArchiveError::IO_FAILURE,
                    "Failed to open '" + subdir_text + "': " + error_text));
            }

            while (iterator != end_iterator) {
                const std::filesystem::path entry_path = iterator->path();
                const ArchiveOutcome<std::filesystem::file_status> entry_status
                    = inspect_symlink_status(entry_path);
                if (!entry_status) {
                    return ArchiveOutcome<std::vector<std::string>>::failure(*entry_status.error());
                }

                if (entry_status.value()->type() == std::filesystem::file_type::symlink) {
                    const std::string entry_path_text = entry_path.string();
                    return ArchiveOutcome<std::vector<std::string>>::failure(make_failure(
                        ArchiveError::UNSAFE_PATH,
                        "Archive entry '" + entry_path_text + "' is a symlink and is refused."));
                }

                if (entry_status.value()->type() == std::filesystem::file_type::regular) {
                    const std::filesystem::path entry_filename = entry_path.filename();
                    const std::string entry_name = entry_filename.string();
                    std::string relative_path = std::string(subdir) + "/" + entry_name;
                    relative_files.push_back(std::move(relative_path));
                }

                iterator.increment(error);
                if (error) {
                    const std::string subdir_text = subdir_path.string();
                    const std::string error_text = error.message();
                    return ArchiveOutcome<std::vector<std::string>>::failure(make_failure(
                        ArchiveError::IO_FAILURE,
                        "Failed while reading '" + subdir_text + "': " + error_text));
                }
            }
        }

        std::sort(relative_files.begin(), relative_files.end());
        return ArchiveOutcome<std::vector<std::string>>::success(std::move(relative_files));
    }

    // Appends every non-empty bundle in char_dir to out_bundles, in directory order.
    ArchiveStatus append_bundles_in(
        const std::filesystem::path& char_dir, std::vector<BundleSummary>& out_bundles)
    {
        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(char_dir, error);
        if (error) {
            const std::string char_dir_text = char_dir.string();
            const std::string error_text = error.message();
            return ArchiveStatus::failure(make_failure(
                ArchiveError::IO_FAILURE,
                "Failed to open archive directory '" + char_dir_text + "': " + error_text));
        }

        while (iterator != end_iterator) {
            const std::filesystem::path entry_path = iterator->path();
            const ArchiveOutcome<std::filesystem::file_status> entry_status
                = inspect_symlink_status(entry_path);
            if (!entry_status) {
                return ArchiveStatus::failure(*entry_status.error());
            }

            if (entry_status.value()->type() == std::filesystem::file_type::directory) {
                const std::filesystem::path entry_filename = entry_path.filename();
                const std::string bundle_id = entry_filename.string();
                const ParsedBundleId parsed = parse_bundle_id(bundle_id);
                if (parsed.valid) {
                    BundleSummary summary;
                    summary.bundle_id = bundle_id;
                    const std::uint64_t max_long
                        = static_cast<std::uint64_t>(std::numeric_limits<long>::max());
                    if (parsed.idnum <= max_long) {
                        summary.idnum = static_cast<long>(parsed.idnum);
                    }

                    summary.bundle_dir = entry_path;
                    const ArchiveOutcome<std::vector<std::string>> files
                        = collect_bundle_files(summary.bundle_dir);
                    if (!files) {
                        return ArchiveStatus::failure(*files.error());
                    }

                    if (!files.value()->empty()) {
                        summary.relative_files = *files.value();
                        out_bundles.push_back(std::move(summary));
                    }
                }
            }

            iterator.increment(error);
            if (error) {
                const std::string char_dir_text = char_dir.string();
                const std::string error_text = error.message();
                return ArchiveStatus::failure(make_failure(
                    ArchiveError::IO_FAILURE,
                    "Failed while reading archive directory '" + char_dir_text + "': " + error_text));
            }
        }

        return ArchiveStatus::success({ });
    }

    // Returns whether any of folders already holds an entry called candidate_id.
    ArchiveOutcome<bool> is_bundle_id_taken(
        const std::vector<std::filesystem::path>& folders, std::string_view candidate_id)
    {
        for (const std::filesystem::path& folder : folders) {
            const std::filesystem::path entry = folder / candidate_id;
            const ArchiveOutcome<std::filesystem::file_status> status
                = inspect_symlink_status(entry);
            if (!status) {
                return ArchiveOutcome<bool>::failure(*status.error());
            }

            if (status.value()->type() != std::filesystem::file_type::not_found) {
                return ArchiveOutcome<bool>::success(true);
            }
        }

        return ArchiveOutcome<bool>::success(false);
    }

    // Creates a unique owner-only subdirectory under char_dir named <base_id>[-<seq>], passing over
    // names already used in existing_folders.
    ArchiveOutcome<ReservedDirectory> reserve_unique_private_directory(
        const std::filesystem::path& char_dir,
        const std::vector<std::filesystem::path>& existing_folders,
        std::string_view normalized_name, std::string_view base_id)
    {
        for (int sequence = 1; sequence <= MAX_BUNDLE_SEQUENCE; ++sequence) {
            std::string candidate_id(base_id);
            if (sequence > 1) {
                const std::string sequence_text = std::to_string(sequence);
                candidate_id += "-" + sequence_text;
            }

            const ArchiveOutcome<bool> taken = is_bundle_id_taken(existing_folders, candidate_id);
            if (!taken) {
                return ArchiveOutcome<ReservedDirectory>::failure(*taken.error());
            }

            if (*taken.value()) {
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
                    std::string message
                        = "Failed to restrict permissions on legacy archive directory '" + candidate_text + "': " + perm_error_text;
                    remove_empty_directory_best_effort(candidate_dir, message);
                    return ArchiveOutcome<ReservedDirectory>::failure(
                        make_failure(ArchiveError::IO_FAILURE, std::move(message)));
                }

                return ArchiveOutcome<ReservedDirectory>::success(
                    ReservedDirectory { std::move(candidate_dir), std::move(candidate_id) });
            }

            if (create_error && create_error != std::errc::file_exists) {
                const std::string candidate_text = candidate_dir.string();
                const std::string create_error_text = create_error.message();
                return ArchiveOutcome<ReservedDirectory>::failure(make_failure(
                    ArchiveError::IO_FAILURE,
                    "Failed to reserve legacy archive directory '" + candidate_text + "': " + create_error_text));
            }
        }

        const std::string name_text(normalized_name);
        return ArchiveOutcome<ReservedDirectory>::failure(make_failure(
            ArchiveError::CONFLICT,
            "Exhausted archive directory sequence numbers for character '" + name_text + "'."));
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

ArchiveOutcome<ReservedBundle> reserve_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, long migrated_at, long idnum)
{
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return ArchiveOutcome<ReservedBundle>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for legacy archive."));
    }

    const ArchiveOutcome<std::vector<std::filesystem::path>> existing_folders
        = find_character_folders(root_directory, normalized_name);
    if (!existing_folders) {
        return ArchiveOutcome<ReservedBundle>::failure(*existing_folders.error());
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    const std::string encoded_name = encode_portable_segment(normalized_name);
    const ArchiveOutcome<std::filesystem::path> char_dir
        = ensure_archive_path_private(root_directory, bucket, encoded_name);
    if (!char_dir) {
        return ArchiveOutcome<ReservedBundle>::failure(*char_dir.error());
    }

    const long safe_timestamp = std::max(0L, migrated_at);
    const long safe_idnum = std::max(0L, idnum);
    const std::string timestamp_text = std::to_string(safe_timestamp);
    const std::string idnum_text = std::to_string(safe_idnum);
    const std::string base_id = timestamp_text + "-" + idnum_text;

    const ArchiveOutcome<ReservedDirectory> reserved_dir = reserve_unique_private_directory(
        *char_dir.value(), *existing_folders.value(), normalized_name, base_id);
    if (!reserved_dir) {
        return ArchiveOutcome<ReservedBundle>::failure(*reserved_dir.error());
    }

    const std::filesystem::path players_subdir = reserved_dir.value()->dir / "players";
    const ArchiveStatus players_status = create_directory_private(players_subdir);
    if (!players_status) {
        ArchiveFailure failure = *players_status.error();
        remove_empty_directory_best_effort(reserved_dir.value()->dir, failure.message);
        return ArchiveOutcome<ReservedBundle>::failure(std::move(failure));
    }

    ReservedBundle reserved;
    reserved.bundle_dir = reserved_dir.value()->dir;
    reserved.bundle_id = reserved_dir.value()->id;
    reserved.character_name = normalized_name;
    reserved.active = true;
    return ArchiveOutcome<ReservedBundle>::success(std::move(reserved));
}

ArchiveStatus release_reserved_bundle(ReservedBundle& in_out_reserved)
{
    if (!in_out_reserved.active) {
        return ArchiveStatus::success({ });
    }

    std::string cleanup_error;
    cleanup_empty_bundle_tree(in_out_reserved.bundle_dir, cleanup_error);
    const std::filesystem::path char_dir = in_out_reserved.bundle_dir.parent_path();
    remove_empty_directory_best_effort(char_dir, cleanup_error);
    in_out_reserved.active = false;
    if (!cleanup_error.empty()) {
        return ArchiveStatus::failure(
            make_failure(ArchiveError::IO_FAILURE, std::move(cleanup_error)));
    }

    return ArchiveStatus::success({ });
}

ArchiveOutcome<ArchivedBundle> archive_files(
    ReservedBundle& in_out_reserved, const LegacyFileSet& sources)
{
    if (!in_out_reserved.active || in_out_reserved.bundle_dir.empty()) {
        return ArchiveOutcome<ArchivedBundle>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Archive bundle is not reserved."));
    }

    std::vector<ArchivedFile> moved;
    std::string warning;
    const ArchiveStatus move_status
        = archive_legacy_file_set(in_out_reserved.bundle_dir, sources, moved, warning);
    if (!move_status) {
        ArchiveFailure failure = *move_status.error();
        ArchivedBundle partial {
            in_out_reserved.bundle_dir, in_out_reserved.bundle_id, std::move(moved), ""
        };
        const ArchiveOutcome<RollbackResult> rolled_back = rollback_archived_bundle(partial);
        if (!rolled_back) {
            append_error(failure.message, "Rollback also failed: " + rolled_back.error()->message);
            failure.code = ArchiveError::ROLLBACK_INCOMPLETE;
            failure.unrestored_files = std::move(partial.moved_files);
        } else if (!rolled_back.value()->warning.empty()) {
            append_error(failure.message, "Rollback cleanup warning: " + rolled_back.value()->warning);
        }

        in_out_reserved.active = false;
        return ArchiveOutcome<ArchivedBundle>::failure(std::move(failure));
    }

    ArchivedBundle archived;
    archived.bundle_dir = in_out_reserved.bundle_dir;
    archived.bundle_id = in_out_reserved.bundle_id;
    archived.moved_files = std::move(moved);
    archived.warning = std::move(warning);
    in_out_reserved.active = false;
    return ArchiveOutcome<ArchivedBundle>::success(std::move(archived));
}

ArchiveOutcome<ArchivedBundle> archive_remaining_files_into_bundle(
    const std::filesystem::path& bundle_dir, std::string_view bundle_id,
    const LegacyFileSet& sources)
{
    if (bundle_dir.empty()) {
        return ArchiveOutcome<ArchivedBundle>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Existing archive bundle path is empty."));
    }

    const ArchiveOutcome<std::filesystem::file_status> bundle_status
        = inspect_symlink_status(bundle_dir);
    if (!bundle_status) {
        return ArchiveOutcome<ArchivedBundle>::failure(*bundle_status.error());
    }

    if (bundle_status.value()->type() != std::filesystem::file_type::directory) {
        const std::string bundle_text = bundle_dir.string();
        const std::string safe_bundle = sanitize_diagnostic_text(bundle_text);
        return ArchiveOutcome<ArchivedBundle>::failure(make_failure(
            ArchiveError::UNSAFE_PATH,
            "Existing archive bundle '" + safe_bundle + "' is not a regular directory."));
    }

    for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
        const std::filesystem::path subdir_path = bundle_dir / subdir;
        const ArchiveOutcome<std::filesystem::file_status> subdir_status
            = inspect_symlink_status(subdir_path);
        if (!subdir_status) {
            return ArchiveOutcome<ArchivedBundle>::failure(*subdir_status.error());
        }

        if (subdir_status.value()->type() != std::filesystem::file_type::not_found
            && subdir_status.value()->type() != std::filesystem::file_type::directory) {
            const std::string safe_subdir = sanitize_diagnostic_text(subdir);
            return ArchiveOutcome<ArchivedBundle>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Existing archive subdirectory '" + safe_subdir + "' is not a regular directory."));
        }
    }

    std::vector<ArchivedFile> moved;
    std::string warning;
    const ArchiveStatus move_status
        = archive_legacy_file_set(bundle_dir, sources, moved, warning);
    if (!move_status) {
        // Roll back only files moved by this call; leave previously stuck files in bundle_dir intact.
        ArchiveFailure failure = *move_status.error();
        std::string rollback_error;
        std::vector<ArchivedFile> remaining_moved;
        remaining_moved.reserve(moved.size());
        for (auto iterator = moved.rbegin(); iterator != moved.rend(); ++iterator) {
            const ArchiveOutcome<std::string> restored
                = move_file_preserving_metadata(iterator->archived_path, iterator->original_path);
            if (!restored) {
                append_error(rollback_error, restored.error()->message);
                remaining_moved.push_back(*iterator);
            } else if (!restored.value()->empty()) {
                append_error(failure.message, *restored.value());
            }
        }

        if (!remaining_moved.empty()) {
            std::reverse(remaining_moved.begin(), remaining_moved.end());
            failure.code = ArchiveError::ROLLBACK_INCOMPLETE;
            failure.unrestored_files = std::move(remaining_moved);
            append_error(failure.message, "Rollback also failed: " + rollback_error);
        }

        return ArchiveOutcome<ArchivedBundle>::failure(std::move(failure));
    }

    ArchivedBundle archived;
    archived.bundle_dir = bundle_dir;
    archived.bundle_id = std::string(bundle_id);
    archived.moved_files = std::move(moved);
    archived.warning = std::move(warning);
    return ArchiveOutcome<ArchivedBundle>::success(std::move(archived));
}

ArchiveOutcome<RollbackResult> rollback_archived_bundle(ArchivedBundle& in_out_archived)
{
    std::vector<ArchivedFile> unrestored;
    std::string metadata_warnings;
    std::string failure_message;
    for (auto iterator = in_out_archived.moved_files.rbegin();
        iterator != in_out_archived.moved_files.rend(); ++iterator) {
        const ArchiveOutcome<std::string> moved
            = move_file_preserving_metadata(iterator->archived_path, iterator->original_path);
        if (!moved) {
            unrestored.push_back(*iterator);
            append_error(failure_message, moved.error()->message);
        } else if (!moved.value()->empty()) {
            append_error(metadata_warnings, *moved.value());
        }
    }

    if (unrestored.empty()) {
        in_out_archived.moved_files.clear();
        cleanup_empty_bundle_tree(in_out_archived.bundle_dir, metadata_warnings);
        return ArchiveOutcome<RollbackResult>::success(
            RollbackResult { std::move(metadata_warnings) });
    }

    append_error(failure_message, metadata_warnings);
    std::reverse(unrestored.begin(), unrestored.end());
    in_out_archived.moved_files = unrestored;
    return ArchiveOutcome<RollbackResult>::failure(ArchiveFailure {
        ArchiveError::ROLLBACK_INCOMPLETE,
        std::move(failure_message),
        std::move(unrestored) });
}

ArchiveOutcome<std::vector<BundleSummary>> list_bundles(
    const std::filesystem::path& root_directory, std::string_view character_name)
{
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return ArchiveOutcome<std::vector<BundleSummary>>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for legacy archive."));
    }

    const ArchiveOutcome<std::vector<std::filesystem::path>> folders
        = find_character_folders(root_directory, normalized_name);
    if (!folders) {
        return ArchiveOutcome<std::vector<BundleSummary>>::failure(*folders.error());
    }

    std::vector<BundleSummary> bundles;
    const std::vector<std::filesystem::path>& folder_list = *folders.value();
    for (const std::filesystem::path& folder : folder_list) {
        const ArchiveStatus listed = append_bundles_in(folder, bundles);
        if (!listed) {
            return ArchiveOutcome<std::vector<BundleSummary>>::failure(*listed.error());
        }
    }

    std::sort(bundles.begin(), bundles.end(),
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

    return ArchiveOutcome<std::vector<BundleSummary>>::success(std::move(bundles));
}

ArchiveOutcome<RestoreResult> restore_bundle(const std::filesystem::path& root_directory,
    std::string_view character_name, std::string_view bundle_id)
{
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return ArchiveOutcome<RestoreResult>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for legacy restore."));
    }

    if (!is_safe_single_segment(bundle_id)) {
        return ArchiveOutcome<RestoreResult>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid archive bundle identifier."));
    }

    const ParsedBundleId parsed_bundle_id = parse_bundle_id(bundle_id);
    if (!parsed_bundle_id.valid) {
        return ArchiveOutcome<RestoreResult>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid archive bundle identifier."));
    }

    const ArchiveOutcome<std::vector<std::filesystem::path>> folders
        = find_character_folders(root_directory, normalized_name);
    if (!folders) {
        return ArchiveOutcome<RestoreResult>::failure(*folders.error());
    }

    std::filesystem::path bundle_dir;
    const std::vector<std::filesystem::path>& folder_list = *folders.value();
    for (const std::filesystem::path& folder : folder_list) {
        std::filesystem::path candidate_dir = folder / bundle_id;
        const ArchiveOutcome<std::filesystem::file_status> candidate_status
            = inspect_symlink_status(candidate_dir);
        if (!candidate_status) {
            return ArchiveOutcome<RestoreResult>::failure(*candidate_status.error());
        }

        if (candidate_status.value()->type() != std::filesystem::file_type::directory) {
            continue;
        }

        if (!bundle_dir.empty()) {
            const std::string bundle_id_text(bundle_id);
            const std::string first_text = bundle_dir.string();
            const std::string second_text = candidate_dir.string();
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Archive bundle '" + bundle_id_text + "' exists twice, as '" + first_text
                    + "' and '" + second_text + "'; move one aside to restore the other."));
        }

        bundle_dir = std::move(candidate_dir);
    }

    if (bundle_dir.empty()) {
        const std::string bundle_id_text(bundle_id);
        return ArchiveOutcome<RestoreResult>::failure(make_failure(
            ArchiveError::NOT_FOUND,
            "Archive bundle '" + bundle_id_text + "' was not found for character '" + normalized_name + "'."));
    }

    const ArchiveOutcome<std::vector<std::string>> relative_files = collect_bundle_files(bundle_dir);
    if (!relative_files) {
        return ArchiveOutcome<RestoreResult>::failure(*relative_files.error());
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> planned_copies;
    planned_copies.reserve(relative_files.value()->size());
    std::unordered_set<std::string> seen_destinations;
    bool has_player_file = false;

    const std::vector<std::string>& relative_file_list = *relative_files.value();
    for (const std::string& relative_file : relative_file_list) {
        const std::string_view relative_view(relative_file);
        const std::size_t slash_pos = relative_view.find('/');
        if (slash_pos == std::string_view::npos) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_relative = sanitize_diagnostic_text(relative_file);
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Archive bundle '" + bundle_id_text + "' contains a malformed relative entry '" + safe_relative + "'."));
        }

        const std::string_view subdir = relative_view.substr(0, slash_pos);
        const std::string_view encoded_basename = relative_view.substr(slash_pos + 1);
        const std::string decoded_basename = decode_portable_segment(encoded_basename);
        if (!is_safe_single_segment(decoded_basename)) {
            const std::string bundle_id_text(bundle_id);
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Archive bundle '" + bundle_id_text + "' contains an unsafe filename."));
        }

        if (!is_expected_archived_filename(subdir, decoded_basename, normalized_name)) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_relative = sanitize_diagnostic_text(relative_file);
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Archive bundle '" + bundle_id_text + "' contains unexpected file '" + safe_relative
                    + "' for character '" + normalized_name + "'."));
        }

        const std::filesystem::path destination = root_directory / subdir / bucket / decoded_basename;
        const std::string destination_key = destination.string();
        const auto [inserted_iterator, inserted] = seen_destinations.insert(destination_key);
        if (!inserted) {
            const std::string bundle_id_text(bundle_id);
            const std::string safe_destination = sanitize_diagnostic_text(destination_key);
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Archive bundle '" + bundle_id_text + "' contains duplicate destination '" + safe_destination + "'."));
        }

        if (subdir == "players") {
            has_player_file = true;
        }

        std::filesystem::path source = bundle_dir / subdir / encoded_basename;
        planned_copies.emplace_back(std::move(source), destination);
    }

    if (!has_player_file) {
        const std::string bundle_id_text(bundle_id);
        return ArchiveOutcome<RestoreResult>::failure(make_failure(
            ArchiveError::NOT_FOUND,
            "Archive bundle '" + bundle_id_text + "' does not contain a player file."));
    }

    // Reject symlinked live top-level and bucket directories (players, plrobjs, exploits) before writing.
    for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
        const std::filesystem::path subdir_path = root_directory / subdir;
        const ArchiveOutcome<std::filesystem::file_status> subdir_status
            = inspect_symlink_status(subdir_path);
        if (!subdir_status) {
            return ArchiveOutcome<RestoreResult>::failure(*subdir_status.error());
        }

        if (subdir_status.value()->type() != std::filesystem::file_type::not_found
            && subdir_status.value()->type() != std::filesystem::file_type::directory) {
            const std::string subdir_text = subdir_path.string();
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Live directory '" + subdir_text + "' is not a regular directory."));
        }

        if (subdir_status.value()->type() == std::filesystem::file_type::directory) {
            const std::filesystem::path bucket_path = subdir_path / bucket;
            const ArchiveOutcome<std::filesystem::file_status> bucket_status
                = inspect_symlink_status(bucket_path);
            if (!bucket_status) {
                return ArchiveOutcome<RestoreResult>::failure(*bucket_status.error());
            }

            if (bucket_status.value()->type() != std::filesystem::file_type::not_found
                && bucket_status.value()->type() != std::filesystem::file_type::directory) {
                const std::string bucket_text = bucket_path.string();
                return ArchiveOutcome<RestoreResult>::failure(make_failure(
                    ArchiveError::UNSAFE_PATH,
                    "Live bucket directory '" + bucket_text + "' is not a regular directory."));
            }
        }
    }

    const std::filesystem::path players_bucket_dir = root_directory / "players" / bucket;
    const ArchiveStatus live_status = check_no_live_player_file(players_bucket_dir, normalized_name);
    if (!live_status) {
        return ArchiveOutcome<RestoreResult>::failure(*live_status.error());
    }

    // An object or exploits file the bundle lacks must not be live either, or the restored character
    // would have the gear or history of a later save.
    const std::array<std::filesystem::path, 2> companion_files {
        root_directory / "plrobjs" / bucket / (normalized_name + keys::LEGACY_INVENTORY_SUFFIX),
        root_directory / "exploits" / bucket / (normalized_name + keys::LEGACY_EXPLOITS_SUFFIX)
    };
    std::vector<std::filesystem::path> files_to_be_absent(companion_files.begin(), companion_files.end());
    for (const auto& [source, destination] : planned_copies) {
        files_to_be_absent.push_back(destination);
    }

    for (const std::filesystem::path& destination : files_to_be_absent) {
        const ArchiveOutcome<std::filesystem::file_status> destination_status
            = inspect_symlink_status(destination);
        if (!destination_status) {
            return ArchiveOutcome<RestoreResult>::failure(*destination_status.error());
        }

        if (destination_status.value()->type() != std::filesystem::file_type::not_found) {
            const std::string destination_text = destination.string();
            return ArchiveOutcome<RestoreResult>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Refusing to restore: destination file '" + destination_text
                    + "' already exists. It may be left over from a save after the conversion; move it aside to restore."));
        }
    }

    std::vector<std::filesystem::path> written;
    written.reserve(planned_copies.size());
    std::string metadata_warnings;
    const auto rollback_written = [&written](ArchiveFailure& in_out_failure) -> void {
        bool rollback_had_error = false;
        for (auto iterator = written.rbegin(); iterator != written.rend(); ++iterator) {
            std::error_code remove_error;
            std::filesystem::remove(*iterator, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                rollback_had_error = true;
                const std::string path_text = iterator->string();
                const std::string remove_error_text = remove_error.message();
                append_error(in_out_failure.message,
                    "Rollback failed for '" + path_text + "': " + remove_error_text);
            }
        }

        if (rollback_had_error) {
            in_out_failure.code = ArchiveError::ROLLBACK_INCOMPLETE;
        }
    };

    for (const auto& [source, destination] : planned_copies) {
        const std::filesystem::path bucket_directory = destination.parent_path();
        const std::filesystem::path store_directory = bucket_directory.parent_path();
        if (!store_directory.empty() && store_directory != root_directory) {
            const ArchiveStatus store_status = create_directory_private(store_directory);
            if (!store_status) {
                ArchiveFailure failure = *store_status.error();
                rollback_written(failure);
                return ArchiveOutcome<RestoreResult>::failure(std::move(failure));
            }
        }

        if (!bucket_directory.empty()) {
            const ArchiveStatus bucket_status = create_directory_private(bucket_directory);
            if (!bucket_status) {
                ArchiveFailure failure = *bucket_status.error();
                rollback_written(failure);
                return ArchiveOutcome<RestoreResult>::failure(std::move(failure));
            }
        }

        const ArchiveOutcome<std::string> copied
            = copy_file_complete(source, destination);
        if (!copied) {
            ArchiveFailure failure = *copied.error();
            rollback_written(failure);
            return ArchiveOutcome<RestoreResult>::failure(std::move(failure));
        }

        append_error(metadata_warnings, *copied.value());
        written.push_back(destination);
    }

    RestoreResult result;
    result.bundle_id = std::string(bundle_id);
    result.restored_files = std::move(written);
    result.warning = std::move(metadata_warnings);
    return ArchiveOutcome<RestoreResult>::success(std::move(result));
}

ArchiveOutcome<AccountBackupResult> backup_replaced_account_files(
    const std::filesystem::path& root_directory, std::string_view character_name,
    long backed_up_at, long idnum, const std::vector<std::filesystem::path>& source_files)
{
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return ArchiveOutcome<AccountBackupResult>::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for account backup."));
    }

    std::vector<std::pair<std::filesystem::path, std::string>> files_to_copy;
    files_to_copy.reserve(source_files.size());
    std::unordered_set<std::string> seen_encoded_names;
    for (const std::filesystem::path& source : source_files) {
        if (source.empty()) {
            continue;
        }

        // Report only the basename in diagnostics because source paths under accounts/ embed email addresses.
        const std::filesystem::path filename = source.filename();
        const std::string filename_text = filename.string();
        const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(source);
        if (!status) {
            return ArchiveOutcome<AccountBackupResult>::failure(make_failure(
                status.error()->code,
                "Failed to inspect account file '" + filename_text + "'."));
        }

        if (status.value()->type() == std::filesystem::file_type::not_found) {
            continue;
        }

        if (status.value()->type() != std::filesystem::file_type::regular) {
            return ArchiveOutcome<AccountBackupResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Account file '" + filename_text + "' is not a regular file."));
        }

        if (!is_safe_single_segment(filename_text)) {
            return ArchiveOutcome<AccountBackupResult>::failure(make_failure(
                ArchiveError::UNSAFE_PATH,
                "Account file '" + filename_text + "' has an unsafe filename."));
        }

        std::string encoded_name = encode_portable_segment(filename_text);
        const auto [inserted_iterator, inserted] = seen_encoded_names.insert(encoded_name);
        if (!inserted) {
            return ArchiveOutcome<AccountBackupResult>::failure(make_failure(
                ArchiveError::CONFLICT,
                "Duplicate account backup filename '" + encoded_name + "'."));
        }

        files_to_copy.emplace_back(source, std::move(encoded_name));
    }

    if (files_to_copy.empty()) {
        return ArchiveOutcome<AccountBackupResult>::success(AccountBackupResult { });
    }

    const ArchiveOutcome<std::vector<std::filesystem::path>> existing_folders
        = find_character_folders(root_directory, normalized_name);
    if (!existing_folders) {
        return ArchiveOutcome<AccountBackupResult>::failure(*existing_folders.error());
    }

    const std::string_view bucket = keys::player_folder(normalized_name);
    const std::string encoded_character = encode_portable_segment(normalized_name);
    const ArchiveOutcome<std::filesystem::path> char_dir
        = ensure_archive_path_private(root_directory, bucket, encoded_character);
    if (!char_dir) {
        return ArchiveOutcome<AccountBackupResult>::failure(*char_dir.error());
    }

    const long safe_timestamp = std::max(0L, backed_up_at);
    const long safe_idnum = std::max(0L, idnum);
    const std::string timestamp_text = std::to_string(safe_timestamp);
    const std::string idnum_text = std::to_string(safe_idnum);
    const std::string base_id = std::string(REPLACED_ACCOUNT_PREFIX)
        + timestamp_text + "-" + idnum_text;

    const ArchiveOutcome<ReservedDirectory> reserved_backup = reserve_unique_private_directory(
        *char_dir.value(), *existing_folders.value(), normalized_name, base_id);
    if (!reserved_backup) {
        return ArchiveOutcome<AccountBackupResult>::failure(*reserved_backup.error());
    }

    std::vector<std::filesystem::path> copied;
    copied.reserve(files_to_copy.size());
    std::string metadata_warnings;
    const std::filesystem::path& backup_dir = reserved_backup.value()->dir;
    const auto rollback_copied = [&copied, &backup_dir](ArchiveFailure& in_out_failure) -> void {
        const std::size_t before_length = in_out_failure.message.size();
        for (auto iterator = copied.rbegin(); iterator != copied.rend(); ++iterator) {
            std::error_code remove_error;
            std::filesystem::remove(*iterator, remove_error);
            if (remove_error && remove_error != std::errc::no_such_file_or_directory) {
                const std::string path_text = iterator->string();
                const std::string remove_error_text = remove_error.message();
                append_error(in_out_failure.message,
                    "Backup rollback failed for '" + path_text + "': " + remove_error_text);
            }
        }

        remove_empty_directory_best_effort(backup_dir, in_out_failure.message);
        if (in_out_failure.message.size() > before_length) {
            in_out_failure.code = ArchiveError::ROLLBACK_INCOMPLETE;
        }
    };

    for (const auto& [source, encoded_name] : files_to_copy) {
        // Report only the basename in diagnostics because source paths under accounts/ embed email addresses.
        const std::filesystem::path source_filename = source.filename();
        const std::string source_filename_text = source_filename.string();
        const std::filesystem::path destination = backup_dir / encoded_name;
        const ArchiveOutcome<std::string> copied_file
            = copy_file_private_preserving_mtime(source, destination);
        if (!copied_file) {
            ArchiveFailure failure = make_failure(
                copied_file.error()->code,
                "Failed to copy account file '" + source_filename_text + "'.");
            rollback_copied(failure);
            return ArchiveOutcome<AccountBackupResult>::failure(std::move(failure));
        }

        append_error(metadata_warnings, *copied_file.value());
        copied.push_back(destination);
    }

    AccountBackupResult result;
    result.backup_id = reserved_backup.value()->id;
    result.backup_dir = backup_dir;
    result.backed_up_files = std::move(copied);
    result.warning = std::move(metadata_warnings);
    return ArchiveOutcome<AccountBackupResult>::success(std::move(result));
}

ArchiveOutcome<std::vector<std::filesystem::path>> find_unfinished_copies(
    const std::filesystem::path& root_directory, std::string_view character_name)
{
    using Found = ArchiveOutcome<std::vector<std::filesystem::path>>;
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return Found::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for legacy restore."));
    }

    const std::string prefix = "." + normalized_name + ".";
    std::vector<std::filesystem::path> unfinished;
    for (const std::string_view subdir : ARCHIVE_SUBDIRECTORIES) {
        const std::filesystem::path subdir_path = root_directory / subdir;
        const std::filesystem::path folder = subdir_path / keys::player_folder(normalized_name);
        const std::array<std::filesystem::path, 2> directories { subdir_path, folder };
        bool searchable = true;
        for (const std::filesystem::path& directory : directories) {
            const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(directory);
            if (!status) {
                return Found::failure(*status.error());
            }

            if (status.value()->type() != std::filesystem::file_type::directory) {
                searchable = false;
                break;
            }
        }

        if (!searchable) {
            continue; // restore_bundle() refuses a link or a file in place of either directory.
        }

        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(folder, error);
        for (; !error && iterator != end_iterator; iterator.increment(error)) {
            const std::filesystem::path filename = iterator->path().filename();
            const std::string name = filename.string();
            const std::size_t suffix_start = name.rfind(RESTORE_PENDING_SUFFIX);
            const bool ends_with_suffix = suffix_start != std::string::npos
                && suffix_start + RESTORE_PENDING_SUFFIX.size() == name.size();
            if (ends_with_suffix && name.rfind(prefix, 0) == 0) {
                unfinished.push_back(iterator->path());
            }
        }

        if (error) {
            const std::string folder_text = folder.string();
            const std::string error_text = error.message();
            return Found::failure(make_failure(ArchiveError::IO_FAILURE,
                "Failed while reading '" + folder_text + "': " + error_text));
        }
    }
    return Found::success(std::move(unfinished));
}

ArchiveOutcome<std::filesystem::path> find_newest_account_backup(
    const std::filesystem::path& root_directory, std::string_view character_name)
{
    using Found = ArchiveOutcome<std::filesystem::path>;
    const std::string normalized_name = keys::normalize(character_name);
    if (!is_safe_single_segment(normalized_name)) {
        return Found::failure(make_failure(
            ArchiveError::INVALID_ARGUMENT, "Invalid character name for account backup."));
    }

    const ArchiveOutcome<std::vector<std::filesystem::path>> folders
        = find_character_folders(root_directory, normalized_name);
    if (!folders) {
        return Found::failure(*folders.error());
    }

    std::filesystem::path newest;
    ParsedBundleId newest_id;
    const std::vector<std::filesystem::path>& folder_list = *folders.value();
    for (const std::filesystem::path& folder : folder_list) {
        std::error_code error;
        const std::filesystem::directory_iterator end_iterator;
        std::filesystem::directory_iterator iterator(folder, error);
        for (; !error && iterator != end_iterator; iterator.increment(error)) {
            const std::filesystem::path entry_filename = iterator->path().filename();
            const std::string entry_name = entry_filename.string();
            if (entry_name.rfind(REPLACED_ACCOUNT_PREFIX, 0) != 0) {
                continue;
            }

            const std::string_view id_text
                = std::string_view(entry_name).substr(REPLACED_ACCOUNT_PREFIX.size());
            const ParsedBundleId parsed = parse_bundle_id(id_text);
            if (!parsed.valid) {
                continue;
            }

            const std::filesystem::path& entry_path = iterator->path();
            const ArchiveOutcome<std::filesystem::file_status> status = inspect_symlink_status(entry_path);
            if (!status) {
                return Found::failure(*status.error());
            }

            if (status.value()->type() != std::filesystem::file_type::directory) {
                continue;
            }

            // Neither the ID nor the path tells which is newer. They keep the choice the same in
            // whatever order the system lists the entries.
            const bool newer = std::tie(newest_id.migrated_at, newest_id.sequence, newest_id.idnum, newest)
                < std::tie(parsed.migrated_at, parsed.sequence, parsed.idnum, entry_path);
            if (newest.empty() || newer) {
                newest = entry_path;
                newest_id = parsed;
            }
        }

        if (error) {
            const std::string folder_text = folder.string();
            const std::string error_text = error.message();
            return Found::failure(make_failure(ArchiveError::IO_FAILURE,
                "Failed while reading archive directory '" + folder_text + "': " + error_text));
        }
    }
    return Found::success(std::move(newest));
}

ArchiveStatus discard_account_backup(AccountBackupResult& in_out_backup)
{
    if (in_out_backup.backup_dir.empty()) {
        return ArchiveStatus::success({ });
    }

    std::string error_message;
    for (const std::filesystem::path& backup_copy : in_out_backup.backed_up_files) {
        std::error_code remove_error;
        std::filesystem::remove(backup_copy, remove_error);
        if (remove_error) {
            const std::string path_text = backup_copy.string();
            const std::string remove_error_text = remove_error.message();
            append_error(error_message, "Failed to remove '" + path_text + "': " + remove_error_text);
        }
    }

    // A plain remove fails on a folder that still holds anything, so stray entries are reported.
    std::error_code directory_error;
    std::filesystem::remove(in_out_backup.backup_dir, directory_error);
    if (directory_error) {
        const std::string directory_text = in_out_backup.backup_dir.string();
        const std::string directory_error_text = directory_error.message();
        append_error(error_message, "Failed to remove '" + directory_text + "': " + directory_error_text);
    }

    if (!error_message.empty()) {
        return ArchiveStatus::failure(
            make_failure(ArchiveError::IO_FAILURE, std::move(error_message)));
    }

    in_out_backup = AccountBackupResult { };
    return ArchiveStatus::success({ });
}

} // namespace legacy_archive
