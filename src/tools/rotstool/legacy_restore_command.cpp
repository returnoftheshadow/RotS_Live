#include "legacy_restore_command.h"

#include "rots/account_domain/identity_rules.h"
#include "rots/legacy_archive/legacy_character_archive.h"
#include "rots/legacy_player_codec/legacy_player_id.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/storage_fs/player_roster.h"
#include "rots/storage_keys/game_player_paths.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "rotstool_command.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rotstool {
namespace {
    namespace keys = rots::storage_keys;
    using rots::storage_fs::FiledAccount;
    using rots::storage_fs::PlayerRoster;
    using rots::storage_fs::RosterArea;
    using rots::storage_fs::RosterProblem;
    using rots::storage_fs::TakenPlayer;

    // Prefix of every error line emitted by rotstool legacy restore.
    constexpr std::string_view MESSAGE_PREFIX = "rotstool legacy restore: ";
    // Prefix length of "players/" inside BundleSummary::relative_files entries.
    constexpr std::size_t PLAYERS_PREFIX_LENGTH = 8;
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
        const std::chrono::system_clock::duration now = std::chrono::system_clock::now().time_since_epoch();
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now);
        return static_cast<std::int64_t>(seconds.count());
    }

    // Returns the ID in a versioned player file name, or 0 when a long cannot hold it.
    long indexed_idnum(const keys::LegacyPlayerFileName& name)
    {
        constexpr std::uint64_t LARGEST_IDNUM = std::numeric_limits<long>::max();
        if (name.indexed_id > LARGEST_IDNUM) {
            return 0;
        }
        return static_cast<long>(name.indexed_id);
    }

    // Returns why a file over the size limit is refused.
    std::string size_limit_text()
    {
        constexpr std::size_t BYTES_PER_MIB = 1024 * 1024;
        const std::string limit
            = std::to_string(rots::storage_fs::MAX_PLAYER_FILE_BYTES / BYTES_PER_MIB);
        return "a file is larger than " + limit + " MiB, the most an account or player file may be.";
    }

    // Reads one account or player file. When it cannot be read or is over the size limit,
    // out_error_message says so after failure.
    bool read_file(const std::filesystem::path& file_path, std::string_view failure,
        std::string& out_bytes, std::string& out_error_message)
    {
        const rots::outcome::Outcome<std::string, rots::storage_fs::FileReadFailure> bytes = rots::storage_fs::read_player_file(file_path);
        if (bytes) {
            out_bytes = *bytes.value();
            return true;
        }

        out_error_message = failure;
        if (bytes.error()->too_large) {
            out_error_message += ": " + size_limit_text();
        } else {
            out_error_message += ".";
        }
        return false;
    }

    // Extracts the character's idnum from a legacy text player file (first "idnum" line).
    // Fails closed if the file cannot be opened, read, or has a malformed idnum value.
    bool parse_idnum_from_player_file(const std::filesystem::path& file_path,
        bool& out_found, long& out_idnum, std::string& out_error_message)
    {
        out_found = false;
        out_idnum = 0;

        std::string player_text;
        if (!read_file(file_path, "failed to read player file while checking idnum collisions",
                player_text, out_error_message)) {
            return false;
        }

        using rots::legacy_player_codec::LegacyIdStatus;
        const rots::legacy_player_codec::LegacyPlayerId saved = rots::legacy_player_codec::find_legacy_player_id(player_text);
        const bool fits = saved.id >= std::numeric_limits<long>::min()
            && saved.id <= std::numeric_limits<long>::max();
        if (saved.status == LegacyIdStatus::DAMAGED || !fits) {
            out_error_message = "failed to parse idnum from player file while checking idnum collisions.";
            return false;
        }

        out_found = saved.status == LegacyIdStatus::FOUND;
        out_idnum = static_cast<long>(saved.id);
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
    // A name with empty fields counts, because the game indexes its ID too.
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
            const std::optional<keys::LegacyPlayerFileName> file_name = keys::parse_player_file_name(decoded_basename);
            if (file_name && keys::is_saved_version(decoded_basename, file_name->name)) {
                add_unique_positive_idnum(indexed_idnum(*file_name), out_idnums);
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
    bool find_character_owner(const std::vector<FiledAccount>& accounts,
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

    // Resolves and validates the paths of the character's files under accounts_dir: its own, its
    // objects, its exploits and the backup an early conversion could leave. A later import would
    // take any of them for a sign that an account owns the restored character.
    bool resolve_owned_asset_paths(const std::filesystem::path& accounts_dir,
        const FiledAccount& owner, std::string_view normalized_char_name,
        std::vector<std::filesystem::path>& out_paths, std::string& out_error_message)
    {
        out_paths.clear();
        if (owner.folder.empty()) {
            out_error_message = "refusing to restore: owning account has no resolvable asset directory.";
            return false;
        }

        const std::string expected_character = std::string(normalized_char_name) + keys::CHARACTER_SUFFIX;
        const std::string expected_objects = std::string(normalized_char_name) + keys::INVENTORY_SUFFIX;
        const std::string expected_exploits = std::string(normalized_char_name) + keys::EXPLOITS_SUFFIX;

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
            || !keys::owned_asset_path(object_rel, expected_objects)
            || exploits_rel != expected_exploits) {
            out_error_message = "refusing to restore: account-native asset paths are not safe canonical paths.";
            return false;
        }

        const std::array<std::filesystem::path, 4> candidates = {
            owner.folder / character_rel,
            owner.folder / object_rel,
            owner.folder / exploits_rel,
            owner.folder / (std::string(normalized_char_name) + keys::MIGRATION_SUFFIX)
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

    // Returns the refusal for problem, without its path, which can hold an email address.
    std::string refusal_for(const RosterProblem& problem)
    {
        using Kind = RosterProblem::Kind;
        const bool in_accounts = problem.area == RosterArea::ACCOUNTS;
        switch (problem.kind) {
        case Kind::LINK:
            if (in_accounts) {
                return "refusing to restore: symlink encountered inside accounts directory.";
            }
            return "refusing to restore: symlink encountered.";
        case Kind::NOT_A_FOLDER:
            return "refusing to restore: a path that should be a directory is not a regular directory.";
        case Kind::NOT_A_FILE:
            return "refusing to restore: an entry that should be a file is not a regular file.";
        case Kind::UNREADABLE: {
            const std::string reason = problem.error.message();
            return "refusing to restore: could not read a file or directory while checking names and idnums: "
                + reason + ".";
        }
        case Kind::TOO_LARGE:
            return "refusing to restore: " + size_limit_text();
        case Kind::DAMAGED_ACCOUNT:
            return "failed to parse an account record under accounts directory.";
        case Kind::MISPLACED_ACCOUNT:
            return "refusing to restore: account record email does not match its directory path.";
        case Kind::WRONG_LINK:
            return "refusing to restore: account record contains an unsafe character path.";
        case Kind::DAMAGED_PLAYER:
            if (in_accounts) {
                return "failed to parse an account-native character while checking idnum collisions.";
            }
            return "failed to parse idnum from player file while checking idnum collisions.";
        case Kind::NO_ID:
            return "refusing to restore: a player file has contents but no idnum.";
        case Kind::MISSING_EMAIL:
        case Kind::MISSING_CHARACTER:
            break;
        }
        return "refusing to restore: unexpected problem while checking names and idnums.";
    }

    // Returns true when problem does not stop a restore of normalized_target_name. The character's
    // own files cannot hold another character's idnum, and irregular entries are never counted.
    bool is_ignored(const RosterProblem& problem, std::string_view normalized_target_name)
    {
        // The game cannot use a record without an email, so its characters are only names.
        if (problem.kind == RosterProblem::Kind::MISSING_EMAIL) {
            return true;
        }

        if (problem.area == RosterArea::PLAYERS && problem.kind == RosterProblem::Kind::LINK) {
            return false;
        }
        return problem.irregular || problem.name == normalized_target_name;
    }

    // Which of a roster's problems to check.
    enum class ProblemScope {
        ACCOUNT_RECORDS, // Those that may hide who owns a character.
        PLAYER_FILES // The rest, which may hide an idnum in use.
    };

    // Refuses the restore when the lib has a problem of this scope that matters to it.
    bool check_roster_problems(const PlayerRoster& roster, ProblemScope scope,
        std::string_view normalized_target_name, std::string& out_error_message)
    {
        for (const RosterProblem& problem : roster.problems) {
            const bool is_record = problem.area == RosterArea::ACCOUNTS && problem.character == 0;
            if (is_record != (scope == ProblemScope::ACCOUNT_RECORDS)
                || problem.kind == RosterProblem::Kind::MISSING_CHARACTER
                || is_ignored(problem, normalized_target_name)) {
                continue;
            }

            out_error_message = refusal_for(problem);
            if (problem.area != RosterArea::ACCOUNTS) {
                out_error_message += " Path: '" + problem.path.generic_string() + "'.";
            }
            return false;
        }

        return true;
    }

    // Warns of each other character that an account lists without having its file.
    void warn_of_missing_characters(
        const PlayerRoster& roster, std::string_view normalized_target_name, std::ostream& err)
    {
        for (const RosterProblem& problem : roster.problems) {
            if (problem.kind == RosterProblem::Kind::MISSING_CHARACTER
                && problem.name != normalized_target_name) {
                emit_error(err, "warning: an account lists character '" + problem.name + "', which has no character file; the name stays reserved.");
            }
        }
    }

    // Refuses the restore when another character already uses an idnum in target_idnums.
    bool check_idnum_collision(const PlayerRoster& roster, std::string_view normalized_target_name,
        const std::vector<long>& target_idnums, std::string& out_error_message)
    {
        for (const TakenPlayer& player : roster.players) {
            if (player.irregular || player.name == normalized_target_name) {
                continue;
            }

            for (const long target_id : target_idnums) {
                if (target_id <= 0 || player.id != static_cast<std::uint64_t>(target_id)) {
                    continue;
                }

                std::string kind = "live legacy";
                if (player.area == RosterArea::ACCOUNTS) {
                    kind = "account-native";
                } else if (player.area == RosterArea::UNCLAIMED) {
                    kind = "unclaimed";
                }

                out_error_message = "refusing to restore: idnum " + std::to_string(target_id)
                    + " is already in use by " + kind + " character '" + player.name + "'.";
                return false;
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
        FiledAccount& owner, std::string_view normalized_char_name,
        const std::vector<std::filesystem::path>& asset_paths, std::int64_t now_seconds,
        bool& out_account_committed, std::string& out_error_message)
    {
        out_account_committed = false;
        if (!verify_no_symlink_components_under(accounts_dir, owner.file, out_error_message)) {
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
            staged_path += keys::DELETE_PENDING_SUFFIX;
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

        const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_account(updated);
        if (!encoded) {
            out_error_message = "failed to encode updated account record.";
            restore_staged();
            return false;
        }

        const std::string& encoded_bytes = *encoded.value();
        if (!write_file_atomic(owner.file, encoded_bytes, out_error_message)) {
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
        if (!read_file(character_path,
                "refusing to unlink: failed to read active account character file", bytes,
                out_error_message)) {
            return false;
        }

        const rots::persistence_codec::Result<rots::persistence_dto::CharacterRecord> decoded = rots::persistence_codec::decode_character(bytes);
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

    // Returns where the game keeps the character's plrobjs/ and exploits/ files.
    std::array<std::filesystem::path, 2> runtime_file_paths(
        const std::filesystem::path& lib, std::string_view normalized_char_name)
    {
        const std::string_view bucket = keys::player_folder(normalized_char_name);
        const std::string name(normalized_char_name);
        return {
            lib / "plrobjs" / bucket / (name + keys::LEGACY_INVENTORY_SUFFIX),
            lib / "exploits" / bucket / (name + keys::LEGACY_EXPLOITS_SUFFIX)
        };
    }

    // Lists the character's existing plrobjs/ and exploits/ files, which belong to the account copy
    // while it is linked: every object save writes plrobjs/<name>.obj before objects.json.
    bool collect_linked_runtime_files(const std::filesystem::path& lib,
        std::string_view normalized_char_name, std::vector<std::filesystem::path>& out_files,
        std::string& out_error_message)
    {
        out_files.clear();
        const std::array<std::filesystem::path, 2> candidates = runtime_file_paths(lib, normalized_char_name);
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

    // Inspects one character-rename.pending file and returns a diagnostic entry when it is
    // unreadable/malformed or involves normalized_char_name; returns std::nullopt for unrelated
    // valid renames. Never includes the account directory path.
    std::optional<std::string> describe_blocking_rename_record(
        const std::filesystem::path& record_path, std::string_view normalized_char_name)
    {
        const std::string quoted_record_file = "'" + std::string(keys::RENAME_RECORD_FILE) + "'";
        const std::string unreadable = quoted_record_file + " (unreadable rename record)";
        std::error_code status_error;
        const std::filesystem::file_status status
            = std::filesystem::symlink_status(record_path, status_error);
        if (status_error || status.type() != std::filesystem::file_type::regular) {
            return unreadable;
        }

        const rots::outcome::Outcome<std::string, rots::storage_fs::FileReadFailure> bytes
            = rots::storage_fs::read_player_file(record_path);
        if (!bytes) {
            return unreadable;
        }

        const std::string& content = *bytes.value();
        std::istringstream stream(content);
        std::string old_name;
        std::string new_name;
        const bool has_old_line = static_cast<bool>(std::getline(stream, old_name));
        const bool has_new_line = static_cast<bool>(std::getline(stream, new_name));
        if (!has_old_line || !has_new_line || old_name.empty() || new_name.empty()) {
            return unreadable;
        }

        const std::string normalized_old = rots::account_domain::normalize_identity(old_name);
        const std::string normalized_new = rots::account_domain::normalize_identity(new_name);
        if (normalized_old.empty() || normalized_new.empty()) {
            return unreadable;
        }

        const bool matches_old = normalized_old == normalized_char_name;
        const bool matches_new = normalized_new == normalized_char_name;
        if (!matches_old && !matches_new) {
            return std::nullopt;
        }

        const std::string safe_old = sanitize_diagnostic_text(old_name);
        const std::string safe_new = sanitize_diagnostic_text(new_name);
        return quoted_record_file + " (renaming " + safe_old + " to " + safe_new + ")";
    }

    // Adds the name of each of the character's files waiting for deletion to in_out_names, and
    // any unreadable or matching pending character rename record note to out_rename_notes.
    // Leaves out the folder, which is an email address. Returns false when the accounts directory
    // could not be searched.
    bool find_files_pending_deletion(const std::filesystem::path& accounts_dir,
        std::string_view normalized_char_name, std::vector<std::string>& in_out_names,
        std::vector<std::string>& out_rename_notes)
    {
        std::error_code error;
        const std::filesystem::file_status status = std::filesystem::symlink_status(accounts_dir, error);
        if (!std::filesystem::is_directory(status)) {
            return true; // scan_player_roster() decides whether this matters.
        }

        const std::string name(normalized_char_name);
        const std::string pending(keys::DELETE_PENDING_SUFFIX);
        const std::array<std::string, 4> pending_names {
            name + keys::CHARACTER_SUFFIX + pending,
            name + keys::INVENTORY_SUFFIX + pending,
            name + keys::EXPLOITS_SUFFIX + pending,
            name + keys::MIGRATION_SUFFIX + pending
        };
        const std::filesystem::recursive_directory_iterator end;
        std::filesystem::recursive_directory_iterator entry(accounts_dir, error);
        for (; !error && entry != end; entry.increment(error)) {
            const std::filesystem::path entry_path = entry->path();
            const std::filesystem::path filename = entry_path.filename();
            const std::string file = filename.string();
            const bool is_rename_record = file == keys::RENAME_RECORD_FILE;
            const bool is_pending_deletion
                = std::find(pending_names.begin(), pending_names.end(), file) != pending_names.end();
            if (is_rename_record) {
                const std::optional<std::string> rename_note
                    = describe_blocking_rename_record(entry_path, normalized_char_name);
                if (rename_note.has_value()) {
                    out_rename_notes.push_back(*rename_note);
                }
            } else if (is_pending_deletion) {
                in_out_names.push_back(file);
            }
        }
        return !error;
    }

    // Refuses the restore while files that an interrupted run set aside or left unfinished remain,
    // because one set aside can be the only live copy. The message names each one and the newest account backup.
    bool check_no_interrupted_run(const std::filesystem::path& lib,
        std::string_view normalized_char_name, std::string& out_error_message)
    {
        const legacy_archive::ArchiveOutcome<std::vector<std::filesystem::path>> unfinished
            = legacy_archive::find_unfinished_copies(lib, normalized_char_name);
        if (!unfinished) {
            out_error_message = "refusing to restore: " + unfinished.error()->message;
            return false;
        }

        std::vector<std::string> pending_names;
        const std::vector<std::filesystem::path>& unfinished_copies = *unfinished.value();
        for (const std::filesystem::path& copy : unfinished_copies) {
            const std::filesystem::path relative = copy.lexically_relative(lib);
            pending_names.push_back(relative.generic_string());
        }

        const std::array<std::filesystem::path, 2> runtime_files = runtime_file_paths(lib, normalized_char_name);
        for (const std::filesystem::path& file : runtime_files) {
            const std::filesystem::path pending = pending_path_for(file);
            std::error_code error;
            const std::filesystem::file_status status = std::filesystem::symlink_status(pending, error);
            if (status.type() != std::filesystem::file_type::not_found) {
                const std::filesystem::path relative = pending.lexically_relative(lib);
                pending_names.push_back(relative.generic_string());
            }
        }

        std::vector<std::string> rename_notes;
        if (!find_files_pending_deletion(
                lib / "accounts", normalized_char_name, pending_names, rename_notes)) {
            out_error_message = "refusing to restore: could not read a file or directory while looking for what an interrupted restore left.";
            return false;
        }

        if (pending_names.empty() && rename_notes.empty()) {
            return true;
        }

        out_error_message = "refusing to restore: an interrupted run left these files, and nothing was changed now:";
        for (const std::string& pending_name : pending_names) {
            out_error_message += " '" + pending_name + "'";
        }

        for (const std::string& rename_note : rename_notes) {
            out_error_message += " " + rename_note;
        }

        const legacy_archive::ArchiveOutcome<std::filesystem::path> backup
            = legacy_archive::find_newest_account_backup(lib, normalized_char_name);
        if (!backup) {
            out_error_message += "; the account backups could not be read: " + backup.error()->message;
        } else if (backup.value()->empty()) {
            out_error_message += "; there is no account backup";
        } else {
            const std::filesystem::path relative = backup.value()->lexically_relative(lib);
            out_error_message += "; the newest account backup is '" + relative.generic_string() + "'";
        }
        out_error_message += ". See \"Recover an interrupted restore\" in docs/rotstool.md.";
        return false;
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

        const legacy_archive::ArchiveStatus discarded
            = legacy_archive::discard_account_backup(in_out_backup);
        if (!discarded) {
            return " (could not remove account backup '" + backup_id + "': "
                + discarded.error()->message + ")";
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

    const std::string normalized_character_name
        = rots::account_domain::normalize_identity(options.character_name);
    if (!check_no_interrupted_run(options.lib, normalized_character_name, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const legacy_archive::ArchiveOutcome<std::vector<legacy_archive::BundleSummary>> listed
        = legacy_archive::list_bundles(options.lib, options.character_name);
    if (!listed) {
        const legacy_archive::ArchiveFailure& list_failure = *listed.error();
        emit_error(err, list_failure.message);
        return EXIT_CODE_FAILURE;
    }

    const std::vector<legacy_archive::BundleSummary>& bundles = *listed.value();
    const legacy_archive::BundleSummary* selected_bundle = nullptr;
    if (!select_bundle(bundles, options.bundle_id, selected_bundle, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const std::string selected_bundle_id = selected_bundle->bundle_id;
    PlayerRoster roster = rots::storage_fs::scan_player_roster(options.lib);
    if (!check_roster_problems(roster, ProblemScope::ACCOUNT_RECORDS, normalized_character_name,
            error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    std::size_t owner_index = std::numeric_limits<std::size_t>::max();
    if (!find_character_owner(roster.accounts, normalized_character_name, owner_index, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    const std::filesystem::path accounts_dir = options.lib / "accounts";
    std::vector<long> archived_idnums;
    if (!resolve_archived_idnums(*selected_bundle, archived_idnums, error_message)) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    // Without an archived idnum there is nothing that another player file could collide with.
    if (!archived_idnums.empty()
        && (!check_roster_problems(roster, ProblemScope::PLAYER_FILES, normalized_character_name,
                error_message)
            || !check_idnum_collision(
                roster, normalized_character_name, archived_idnums, error_message))) {
        emit_error(err, error_message);
        return EXIT_CODE_FAILURE;
    }

    warn_of_missing_characters(roster, normalized_character_name, err);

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
                accounts_dir, roster.accounts[owner_index], normalized_character_name,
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

        const legacy_archive::ArchiveOutcome<legacy_archive::AccountBackupResult> backed_up
            = legacy_archive::backup_replaced_account_files(options.lib, options.character_name,
                backup_time, backup_idnum, files_to_backup);
        if (!backed_up) {
            const legacy_archive::ArchiveFailure& backup_failure = *backed_up.error();
            emit_error(err, "failed to back up the account copy of '" + options.character_name + "' under <dir>/legacy_archive/ (nothing was changed): " + backup_failure.message);
            return EXIT_CODE_FAILURE;
        }

        backup_result = *backed_up.value();
        if (!backup_result.warning.empty()) {
            emit_error(err, "warning: account backup '" + backup_result.backup_id
                    + "' completed with metadata warning.");
        }

        if (!set_files_aside(runtime_files, set_aside, error_message)) {
            const std::string undo_note = undo_account_backup(backup_result, set_aside);
            emit_error(err, error_message + undo_note);
            return EXIT_CODE_FAILURE;
        }
    }

    const legacy_archive::ArchiveOutcome<legacy_archive::RestoreResult> restore_outcome
        = legacy_archive::restore_bundle(
            options.lib, options.character_name, selected_bundle_id);
    if (!restore_outcome) {
        const legacy_archive::ArchiveFailure& restore_failure = *restore_outcome.error();
        std::string undo_note;
        if (has_owner) {
            undo_note = undo_account_backup(backup_result, set_aside);
        }

        emit_error(err, restore_failure.message + undo_note);
        return EXIT_CODE_FAILURE;
    }

    const legacy_archive::RestoreResult& restored = *restore_outcome.value();
    if (!restored.warning.empty()) {
        emit_error(err, "warning: " + restored.warning);
    }

    if (has_owner) {
        const std::int64_t now_seconds = current_time_in_seconds();
        bool account_committed = false;
        if (!unlink_and_delete_account_character(accounts_dir, roster.accounts[owner_index],
                normalized_character_name, account_asset_paths, now_seconds,
                account_committed, error_message)) {
            std::string backup_note;
            if (!backup_result.backup_id.empty()) {
                backup_note = " (account backup retained as '" + backup_result.backup_id + "')";
            }

            if (account_committed) {
                emit_error(err, "warning: " + error_message + backup_note);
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

    std::string_view link_status = "none";
    if (has_owner) {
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
