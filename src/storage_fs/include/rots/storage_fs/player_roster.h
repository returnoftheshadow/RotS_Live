#ifndef ROTS_STORAGE_FS_PLAYER_ROSTER_H
#define ROTS_STORAGE_FS_PLAYER_ROSTER_H

#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/account_record.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

// Which character names and player IDs a game lib already uses. The lib must not change during a
// scan.
namespace rots::storage_fs {

// Largest account or player file that is read. The game's own are a few kilobytes. Decoding one can
// take over a hundred times its size in memory.
inline constexpr std::size_t MAX_PLAYER_FILE_BYTES = 1024 * 1024;

// The top-level folder of the lib that something was found in.
enum class RosterArea {
    ACCOUNTS, // Accounts and the characters they list.
    PLAYERS, // Legacy player files, and copies of deleted characters.
    UNCLAIMED // Converted characters that no account owns.
};

// One account record.
struct FiledAccount {
    std::filesystem::path file; // The record, starting with the lib's path.
    // Folder of its characters' files, starting with the lib's path. Empty for a record that has no
    // email and no folder of its own.
    std::filesystem::path folder;
    persistence_dto::AccountRecord record; // Decoded account data read from file.
};

// One name in use, with one ID when this entry gives one. A character can have several entries.
struct TakenPlayer {
    RosterArea area = RosterArea::PLAYERS; // Top-level lib folder where this entry was found.
    std::string name; // Normalized.
    // 0 when this entry gives none, and the largest value for a number too large to read.
    std::uint64_t id = 0;
    // The entry in players/ is a folder, or its name has letters or gaps where its numbers belong.
    // The game's index still takes the name and ID from it.
    bool irregular = false;
};

// Something that may hide a name or an ID, or that the game would not have written.
struct RosterProblem {
    // Category of anomaly encountered during a roster scan.
    enum class Kind {
        LINK, // A symbolic link.
        NOT_A_FOLDER, // Something else stands where a folder belongs.
        NOT_A_FILE, // Something else stands where a file belongs.
        UNREADABLE, // The system refused to inspect, list or read it.
        TOO_LARGE, // The file is over MAX_PLAYER_FILE_BYTES.
        DAMAGED_ACCOUNT, // The account record cannot be decoded.
        MISPLACED_ACCOUNT, // The record is in the folder of another email.
        MISSING_EMAIL, // The record lists characters but has no email.
        WRONG_LINK, // The record gives a path that cannot be the character's.
        MISSING_CHARACTER, // The record lists a character that has no file.
        DAMAGED_PLAYER, // The player file's contents, or the ID in them, cannot be read.
        NO_ID // Neither the contents of the player file nor its name give an ID.
    };
    Kind kind = Kind::UNREADABLE; // Specific anomaly recorded for this entry.
    RosterArea area = RosterArea::PLAYERS; // Top-level lib folder where the problem occurred.
    // Relative to the lib. Under accounts/ it can hold an email address.
    std::filesystem::path path;
    std::string name; // Normalized name of the character it concerns, or empty.
    bool irregular = false; // As in TakenPlayer.
    std::size_t account = 0; // One-based position of the record in path order, or 0.
    std::size_t character = 0; // One-based position among the record's links, or 0.
    std::error_code error; // The system's reason, for UNREADABLE.
};

// Everything one scan found.
struct PlayerRoster {
    std::vector<FiledAccount> accounts; // Every record that could be decoded.
    std::vector<TakenPlayer> players; // Accounts first, then players/, then unclaimed/.
    std::vector<RosterProblem> problems; // In the same order.
};

// Finds every account, character name and player ID under lib. Never fails: each caller decides
// which problems matter to it.
[[nodiscard]] PlayerRoster scan_player_roster(const std::filesystem::path& lib);

// Why a file was not read.
struct FileReadFailure {
    bool too_large = false; // The file is over MAX_PLAYER_FILE_BYTES.
    std::error_code error; // The system's reason otherwise.
};

// Returns the contents of one account or player file. Follows links, so check the path first.
[[nodiscard]] outcome::Outcome<std::string, FileReadFailure> read_player_file(
    const std::filesystem::path& file);

} // namespace rots::storage_fs

#endif
