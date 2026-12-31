#include "rots/storage_fs/player_roster.h"
#include "rots/legacy_player_codec/legacy_player_id.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_keys/game_player_paths.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <fstream>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace rots::storage_fs {
namespace {
    namespace fs = std::filesystem;
    namespace keys = storage_keys;
    using Kind = RosterProblem::Kind;

    // True for an entry in players/ that the game's index passes over.
    bool skipped_by_index(std::string_view entry)
    {
        return entry.front() == '.' || entry.substr(0, 3) == "CVS";
    }

    // How an account record is laid out under accounts/<bucket>/.
    enum class AccountLayout {
        OWN_FOLDER, // Record lives at <email>/account.json inside its own folder.
        FLAT_FILE // Record lives directly at <name>.json in the bucket folder.
    };

    // Collects one lib's roster. Paths are relative to the lib unless said otherwise.
    class Scanner {
    public:
        explicit Scanner(const fs::path& lib_path)
            : lib(lib_path)
        {
        }

        // Scans accounts/, players/, and unclaimed/ and returns the collected roster.
        PlayerRoster run()
        {
            accounts();
            players();
            unclaimed();
            return std::move(roster);
        }

    private:
        // Adds subject to the roster as a problem of this kind.
        void report(Kind kind, RosterProblem subject, std::error_code error = { })
        {
            subject.kind = kind;
            subject.error = error;
            roster.problems.push_back(std::move(subject));
        }

        // Returns what subject's path is, without following a link, or nullopt after reporting that
        // it could not be inspected.
        std::optional<fs::file_type> inspect(const RosterProblem& subject)
        {
            std::error_code error;
            const fs::file_status status = fs::symlink_status(lib / subject.path, error);
            if (status.type() == fs::file_type::not_found) {
                return fs::file_type::not_found;
            }

            if (error) {
                report(Kind::UNREADABLE, subject, error);
                return std::nullopt;
            }
            return status.type();
        }

        // Returns true when path is a real folder. Reports anything else but a missing one.
        bool is_folder(RosterArea area, const fs::path& path)
        {
            RosterProblem subject;
            subject.area = area;
            subject.path = path;
            const std::optional<fs::file_type> type = inspect(subject);
            if (!type || *type == fs::file_type::not_found) {
                return false;
            }

            if (*type == fs::file_type::symlink) {
                report(Kind::LINK, std::move(subject));
                return false;
            }

            if (*type != fs::file_type::directory) {
                report(Kind::NOT_A_FOLDER, std::move(subject));
                return false;
            }
            return true;
        }

        // Returns the names in a folder in order, without hidden ones, which the game never reads.
        std::vector<std::string> entries(RosterArea area, const fs::path& folder)
        {
            std::vector<std::string> names;
            std::error_code error;
            const fs::directory_iterator end;
            fs::directory_iterator entry(lib / folder, error);
            while (!error && entry != end) {
                // Unlike string(), this cannot fail on a Windows name outside the code page.
                const fs::path& entry_path = entry->path();
                const fs::path filename = entry_path.filename();
                std::string name = filename.u8string();
                if (name.front() != '.') {
                    names.push_back(std::move(name));
                }
                entry.increment(error);
            }

            if (error) {
                RosterProblem subject;
                subject.area = area;
                subject.path = folder;
                report(Kind::UNREADABLE, std::move(subject), error);
            }
            std::sort(names.begin(), names.end());
            return names;
        }

        // Returns true when type is a regular file. Reports anything else.
        bool is_file(fs::file_type type, const RosterProblem& subject)
        {
            if (type == fs::file_type::symlink) {
                report(Kind::LINK, subject);
                return false;
            }

            if (type != fs::file_type::regular) {
                report(Kind::NOT_A_FILE, subject);
                return false;
            }
            return true;
        }

        // Returns the contents of subject's file, or nullopt after reporting why not.
        std::optional<std::string> contents(const RosterProblem& subject)
        {
            const outcome::Outcome<std::string, FileReadFailure> bytes = read_player_file(lib / subject.path);
            if (bytes) {
                return *bytes.value();
            }

            if (bytes.error()->too_large) {
                report(Kind::TOO_LARGE, subject);
            } else {
                report(Kind::UNREADABLE, subject, bytes.error()->error);
            }
            return std::nullopt;
        }

        // Records the ID in a character's JSON text, or that it is damaged.
        void json_character(std::string_view text, const RosterProblem& subject)
        {
            const persistence_codec::Result<persistence_dto::CharacterRecord> decoded = persistence_codec::decode_character(text);
            if (!decoded) {
                report(Kind::DAMAGED_PLAYER, subject);
                return;
            }
            const std::uint64_t id = decoded.value()->persistent_id.value();
            roster.players.push_back({ subject.area, subject.name, id, subject.irregular });
        }

        // Scans every bucket folder under accounts/.
        void accounts()
        {
            if (!is_folder(RosterArea::ACCOUNTS, "accounts")) {
                return;
            }

            const std::vector<std::string> buckets = entries(RosterArea::ACCOUNTS, "accounts");
            for (const std::string& bucket : buckets) {
                RosterProblem subject;
                subject.area = RosterArea::ACCOUNTS;
                subject.path = fs::path("accounts") / fs::u8path(bucket);
                const std::optional<fs::file_type> type = inspect(subject);
                if (type == fs::file_type::symlink) {
                    report(Kind::LINK, std::move(subject));
                } else if (type == fs::file_type::directory) {
                    account_folder(subject.path);
                } else if (type && *type != fs::file_type::regular) {
                    report(Kind::NOT_A_FOLDER, std::move(subject));
                }
            }
        }

        // Reads every account in one folder of accounts/. An entry is an account's own folder, or
        // an old record outside it.
        void account_folder(const fs::path& folder)
        {
            const std::vector<std::string> folder_entries = entries(RosterArea::ACCOUNTS, folder);
            for (const std::string& entry : folder_entries) {
                RosterProblem subject;
                subject.area = RosterArea::ACCOUNTS;
                subject.path = folder / fs::u8path(entry);
                std::optional<fs::file_type> type = inspect(subject);
                if (type == fs::file_type::symlink) {
                    report(Kind::LINK, std::move(subject));
                    continue;
                }

                AccountLayout layout = AccountLayout::FLAT_FILE;
                if (type == fs::file_type::directory) {
                    layout = AccountLayout::OWN_FOLDER;
                    subject.path /= "account.json";
                    type = inspect(subject);
                } else if (type == fs::file_type::regular && subject.path.extension() != ".json") {
                    continue; // The game passes over such a file.
                }

                if (!type || *type == fs::file_type::not_found) {
                    continue;
                }

                ++account_count;
                subject.account = account_count;
                if (is_file(*type, subject)) {
                    account(subject, layout);
                }
            }
        }

        // Reads one account record and the characters it lists.
        void account(const RosterProblem& subject, AccountLayout layout)
        {
            const std::optional<std::string> bytes = contents(subject);
            if (!bytes) {
                return;
            }

            const persistence_codec::Result<persistence_dto::AccountRecord> decoded = persistence_codec::decode_account(*bytes);
            if (!decoded) {
                report(Kind::DAMAGED_ACCOUNT, subject);
                return;
            }

            const persistence_dto::AccountRecord& record = *decoded.value();
            const std::string& email = record.normalized_email;
            const bool own_folder = layout == AccountLayout::OWN_FOLDER;
            fs::path folder;
            if (own_folder) {
                folder = subject.path.parent_path();
            }

            if (!email.empty()) {
                const std::string expected = keys::game_account_folder(email);
                if (own_folder && folder.generic_string() + "/" != expected) {
                    report(Kind::MISPLACED_ACCOUNT, subject);
                }
                folder = fs::path(expected).parent_path();
            } else if (!record.character_links.empty()) {
                report(Kind::MISSING_EMAIL, subject);
            }

            FiledAccount filed { lib / subject.path, { }, record };
            if (!folder.empty()) {
                filed.folder = lib / folder;
            }
            roster.accounts.push_back(std::move(filed));

            // The decoder gives every listed character a link with a normalized name and a path.
            for (std::size_t index = 0; index < record.character_links.size(); ++index) {
                RosterProblem character;
                character.area = RosterArea::ACCOUNTS;
                character.path = subject.path;
                character.name = record.character_links[index].character_name;
                character.account = subject.account;
                character.character = index + 1;
                roster.players.push_back({ RosterArea::ACCOUNTS, character.name });
                if (!folder.empty()) {
                    linked_character(character, folder, record.character_links[index].character_path);
                }
            }
        }

        // Reads one character from the path its account gives, and from the path the game uses when
        // that is another one.
        void linked_character(
            RosterProblem subject, const fs::path& folder, std::string_view linked_path)
        {
            const std::string file = subject.name + keys::CHARACTER_SUFFIX;
            std::vector<fs::path> paths { folder / file };
            if (linked_path != file) {
                if (keys::owned_asset_path(linked_path, file)) {
                    paths.push_back(folder / linked_path);
                } else {
                    report(Kind::WRONG_LINK, subject);
                }
            }

            bool found = false;
            for (const fs::path& path : paths) {
                subject.path = path;
                const std::optional<fs::file_type> type = inspect_below(subject, folder);
                if (type == fs::file_type::not_found) {
                    continue;
                }

                found = true;
                if (!type || !is_file(*type, subject)) {
                    continue;
                }

                if (const std::optional<std::string> bytes = contents(subject)) {
                    json_character(*bytes, subject);
                }
            }

            if (!found) {
                subject.path = paths.back();
                report(Kind::MISSING_CHARACTER, std::move(subject));
            }
        }

        // Like inspect(), but first reports a link or a file that stands where the letter folder
        // around an account's folder, that folder, or one between it and subject's path, belongs.
        std::optional<fs::file_type> inspect_below(
            const RosterProblem& subject, const fs::path& folder)
        {
            RosterProblem parent = subject;
            const fs::path letter_folder = folder.parent_path();
            parent.path = letter_folder.parent_path();
            const fs::path subject_parent = subject.path.parent_path();
            const fs::path below = subject_parent.lexically_relative(parent.path);
            for (const fs::path& part : below) {
                parent.path /= part;
                const std::optional<fs::file_type> type = inspect(parent);
                if (!type || *type == fs::file_type::not_found) {
                    return type;
                }

                if (*type == fs::file_type::symlink) {
                    report(Kind::LINK, std::move(parent));
                    return std::nullopt;
                }

                if (*type != fs::file_type::directory) {
                    report(Kind::NOT_A_FOLDER, std::move(parent));
                    return std::nullopt;
                }
            }
            return inspect(subject);
        }

        // Scans every bucket folder under players/.
        void players()
        {
            if (!is_folder(RosterArea::PLAYERS, "players")) {
                return;
            }

            for (const std::string_view bucket : keys::PLAYER_FOLDERS) {
                const fs::path folder = fs::path("players") / bucket;
                if (!is_folder(RosterArea::PLAYERS, folder)) {
                    continue;
                }

                const std::vector<std::string> folder_entries = entries(RosterArea::PLAYERS, folder);
                for (const std::string& entry : folder_entries) {
                    if (!skipped_by_index(entry)) {
                        player_entry(folder / fs::u8path(entry), entry);
                    }
                }
            }
        }

        // Records the ID in the name of one entry of players/, and the one inside it, which a
        // character takes when it is loaded.
        void player_entry(const fs::path& path, std::string_view entry)
        {
            const std::optional<keys::LegacyPlayerFileName> file_name = keys::parse_player_file_name(entry);
            RosterProblem subject;
            subject.path = path;
            const std::size_t dot = entry.find('.');
            const std::string_view stem = entry.substr(0, dot);
            subject.name = ascii::to_lower_copy(stem);
            subject.irregular = file_name
                && (file_name->fields == keys::PlayerFileFields::OTHER
                    || file_name->fields == keys::PlayerFileFields::NUMBERS_WITH_GAPS);
            const std::optional<fs::file_type> type = inspect(subject);
            if (type == fs::file_type::directory) {
                subject.irregular = true;
            }

            std::uint64_t indexed_id = 0;
            if (file_name && file_name->id_overflowed) {
                indexed_id = std::numeric_limits<std::uint64_t>::max();
            } else if (file_name) {
                indexed_id = file_name->indexed_id;
            }

            roster.players.push_back(
                { RosterArea::PLAYERS, subject.name, indexed_id, subject.irregular });
            if (!type || *type == fs::file_type::directory || !is_file(*type, subject)) {
                return;
            }

            const std::optional<std::string> bytes = contents(subject);
            if (!bytes || bytes->empty()) {
                return;
            }

            // players/ZZZ also keeps copies of deleted characters' JSON files.
            if (bytes->front() == '{') {
                json_character(*bytes, subject);
                return;
            }

            const legacy_player_codec::LegacyPlayerId saved = legacy_player_codec::find_legacy_player_id(*bytes);
            if (saved.status == legacy_player_codec::LegacyIdStatus::DAMAGED) {
                report(Kind::DAMAGED_PLAYER, subject);
            } else if (saved.status == legacy_player_codec::LegacyIdStatus::MISSING) {
                if (indexed_id == 0) {
                    report(Kind::NO_ID, subject);
                }
            } else if (saved.id > 0) {
                const auto id = static_cast<std::uint64_t>(saved.id);
                roster.players.push_back({ subject.area, subject.name, id, subject.irregular });
            }
        }

        // Scans every bucket folder under unclaimed/.
        void unclaimed()
        {
            if (!is_folder(RosterArea::UNCLAIMED, "unclaimed")) {
                return;
            }

            for (const std::string_view bucket : keys::PLAYER_FOLDERS) {
                const fs::path folder = fs::path("unclaimed") / bucket;
                if (!is_folder(RosterArea::UNCLAIMED, folder)) {
                    continue;
                }

                const std::vector<std::string> folder_entries = entries(RosterArea::UNCLAIMED, folder);
                for (const std::string& entry : folder_entries) {
                    const std::size_t dot = entry.find('.');
                    const std::string name = entry.substr(0, dot);
                    if (entry == name + keys::CHARACTER_SUFFIX) {
                        unclaimed_character(folder / fs::u8path(entry), name);
                    }
                }
            }
        }

        // Records one character file under unclaimed/ and its stored ID.
        void unclaimed_character(const fs::path& path, std::string_view name)
        {
            RosterProblem subject;
            subject.area = RosterArea::UNCLAIMED;
            subject.path = path;
            subject.name = keys::normalize(name);
            roster.players.push_back({ subject.area, subject.name });
            const std::optional<fs::file_type> type = inspect(subject);
            if (!type || !is_file(*type, subject)) {
                return;
            }

            if (const std::optional<std::string> bytes = contents(subject)) {
                json_character(*bytes, subject);
            }
        }

        const fs::path& lib; // Borrowed for one run.
        std::size_t account_count = 0; // Account records met so far.
        PlayerRoster roster; // The result so far.
    };
} // namespace

PlayerRoster scan_player_roster(const fs::path& lib)
{
    Scanner scanner(lib);
    return scanner.run();
}

outcome::Outcome<std::string, FileReadFailure> read_player_file(const fs::path& file)
{
    using Response = outcome::Outcome<std::string, FileReadFailure>;
    const auto system_error = []() -> std::error_code {
        if (errno != 0) {
            return { errno, std::generic_category() };
        }
        return std::make_error_code(std::errc::io_error);
    };

    errno = 0;
    std::ifstream input(file, std::ios::binary);
    if (!input.is_open()) {
        return Response::failure({ false, system_error() });
    }

    std::string bytes;
    std::array<char, 4096> chunk;
    // read() turns an exception from the stream's buffer into a bad stream; iterators do not.
    while (input.read(chunk.data(), chunk.size()) || input.gcount() > 0) {
        const auto count = static_cast<std::size_t>(input.gcount());
        if (count > MAX_PLAYER_FILE_BYTES - bytes.size()) {
            return Response::failure({ true, { } });
        }
        bytes.append(chunk.data(), count);
    }

    if (input.bad()) {
        return Response::failure({ false, system_error() });
    }
    return Response::success(std::move(bytes));
}
} // namespace rots::storage_fs
