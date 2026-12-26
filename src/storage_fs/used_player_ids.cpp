#include "rots/storage_fs/used_player_ids.h"
#include "rots/storage_fs/player_id_counter.h"
#include "rots/storage_fs/player_roster.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rots::storage_fs {
namespace {
    namespace disk = std::filesystem;

    // Add one ID in use to in_out_used. 0 means that there is none.
    void add_id(std::uint64_t player_id, UsedPlayerIds& in_out_used)
    {
        if (player_id > HIGHEST_PLAYER_ID) {
            in_out_used.too_high = true;
            return;
        }
        in_out_used.highest = std::max(in_out_used.highest, player_id);
    }

    // Returns the player ID that names a folder in archive/, or the largest value for one too large
    // to read. std::nullopt unless the name is a decimal number above 0.
    std::optional<std::uint64_t> archived_id(std::string_view name)
    {
        if (!std::all_of(name.begin(), name.end(), ascii::is_digit)) {
            return std::nullopt;
        }

        std::uint64_t player_id = 0;
        const std::from_chars_result parsed
            = std::from_chars(name.data(), name.data() + name.size(), player_id);
        if (parsed.ec == std::errc::result_out_of_range) {
            return std::numeric_limits<std::uint64_t>::max();
        }

        if (parsed.ec != std::errc() || player_id == 0) {
            return std::nullopt;
        }
        return player_id;
    }

    // One name in a folder, and whether it is a real folder itself.
    struct Entry {
        std::string name; // As UTF-8, never starting with a dot.
        bool folder = false; // False for a link, and for one that could not be inspected.
    };

    // Returns what is in folder, without names that start with a dot, which the game never reads.
    // Marks in_out_used incomplete when folder cannot be listed to the end.
    std::vector<Entry> visible_entries(const disk::path& folder, UsedPlayerIds& in_out_used)
    {
        std::vector<Entry> entries;
        std::error_code error;
        const disk::directory_iterator end;
        disk::directory_iterator child(folder, error);
        while (!error && child != end) {
            // Unlike string(), this cannot fail on a Windows name outside the code page.
            const disk::path filename = child->path().filename();
            std::string name = filename.u8string();
            if (name.front() != '.') {
                std::error_code status_error;
                const disk::file_status status = child->symlink_status(status_error);
                entries.push_back({ std::move(name), !status_error && disk::is_directory(status) });
            }
            child.increment(error);
        }

        if (error) {
            in_out_used.complete = false;
        }
        return entries;
    }

    // Add the IDs that the folders in archive are named by, or mark in_out_used incomplete.
    void add_archive(const disk::path& archive, UsedPlayerIds& in_out_used)
    {
        std::error_code error;
        const disk::file_status status = disk::symlink_status(archive, error);
        if (status.type() == disk::file_type::not_found) {
            return;
        }

        if (error || !disk::is_directory(status)) {
            in_out_used.complete = false;
            return;
        }

        const std::vector<Entry> entries = visible_entries(archive, in_out_used);
        for (const Entry& entry : entries) {
            const std::optional<std::uint64_t> player_id = archived_id(entry.name);
            if (player_id && entry.folder) {
                add_id(*player_id, in_out_used);
            } else {
                in_out_used.complete = false;
            }
        }
    }

    // Returns every character file that the account record beside it lists.
    std::set<disk::path> listed_character_files(const PlayerRoster& roster)
    {
        std::set<disk::path> files;
        for (const FiledAccount& account : roster.accounts) {
            if (account.file.filename() != "account.json") {
                continue;
            }

            const disk::path folder = account.file.parent_path();
            for (const persistence_dto::AccountRecord::Link& link : account.record.character_links) {
                files.insert(folder / (link.character_name + storage_keys::CHARACTER_SUFFIX));
            }
        }
        return files;
    }

    // True for a real folder. False for a link to one, and when it cannot be inspected.
    bool is_real_folder(const disk::path& path)
    {
        std::error_code error;
        const disk::file_status status = disk::symlink_status(path, error);
        return !error && disk::is_directory(status);
    }

    // Mark in_out_used incomplete when an account's own folder holds a character that the record in
    // it does not list. scan_player_roster() reads only listed ones, and has already reported a
    // link or a file that stands where one of these folders belongs.
    void check_unlisted_characters(
        const disk::path& lib, const PlayerRoster& roster, UsedPlayerIds& in_out_used)
    {
        const disk::path accounts = lib / "accounts";
        if (!is_real_folder(accounts)) {
            return;
        }

        const std::set<disk::path> listed = listed_character_files(roster);
        for (const Entry& bucket : visible_entries(accounts, in_out_used)) {
            if (!bucket.folder) {
                continue;
            }

            const disk::path bucket_path = accounts / disk::u8path(bucket.name);
            for (const Entry& account : visible_entries(bucket_path, in_out_used)) {
                if (!account.folder) {
                    continue;
                }

                const disk::path account_path = bucket_path / disk::u8path(account.name);
                for (const Entry& file : visible_entries(account_path, in_out_used)) {
                    const std::size_t dot = file.name.find('.');
                    const std::string name = file.name.substr(0, dot);
                    const bool character = file.name == name + storage_keys::CHARACTER_SUFFIX;
                    if (character && listed.count(account_path / disk::u8path(file.name)) == 0) {
                        in_out_used.complete = false;
                    }
                }
            }
        }
    }

    // True when the name of a file in players/ gives an ID above 0, even one too large to read.
    bool names_an_id(std::string_view file_name)
    {
        const std::optional<storage_keys::LegacyPlayerFileName> parsed
            = storage_keys::parse_player_file_name(file_name);
        return parsed && (parsed->id_overflowed || parsed->indexed_id > 0);
    }

    // Mark in_out_used incomplete when players/ holds an empty file whose name gives no ID, such as
    // a deleted character's. scan_player_roster() accepts one.
    void check_empty_player_files(const disk::path& lib, UsedPlayerIds& in_out_used)
    {
        const disk::path players = lib / "players";
        if (!is_real_folder(players)) {
            return;
        }

        for (const std::string_view bucket : storage_keys::PLAYER_FOLDERS) {
            const disk::path bucket_path = players / bucket;
            if (!is_real_folder(bucket_path)) {
                continue;
            }

            for (const Entry& entry : visible_entries(bucket_path, in_out_used)) {
                // The game's index passes over names that start with CVS.
                const bool skipped = entry.name.compare(0, 3, "CVS") == 0;
                if (skipped || entry.folder || names_an_id(entry.name)) {
                    continue;
                }

                // The scan has reported anything here that is not a readable regular file.
                std::error_code error;
                const std::uintmax_t size
                    = disk::file_size(bucket_path / disk::u8path(entry.name), error);
                if (!error && size == 0) {
                    in_out_used.complete = false;
                }
            }
        }
    }
} // namespace

UsedPlayerIds find_used_player_ids(const disk::path& lib)
{
    UsedPlayerIds used;
    std::error_code error;
    if (!disk::is_directory(lib, error)) {
        used.complete = false;
        return used;
    }

    const PlayerRoster roster = scan_player_roster(lib);
    used.complete = roster.problems.empty();
    for (const TakenPlayer& player : roster.players) {
        add_id(player.id, used);
    }
    check_unlisted_characters(lib, roster, used);
    check_empty_player_files(lib, used);
    add_archive(lib / "archive", used);
    return used;
}

} // namespace rots::storage_fs
