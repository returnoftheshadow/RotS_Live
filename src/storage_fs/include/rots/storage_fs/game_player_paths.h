#ifndef ROTS_STORAGE_FS_GAME_PLAYER_PATHS_H
#define ROTS_STORAGE_FS_GAME_PLAYER_PATHS_H

#include <string>
#include <string_view>

// Where the game keeps player data, relative to its lib directory and with '/' separators.
namespace rots::storage_fs {

// Folder that groups names by first letter, or "ZZZ" when it is not a lower-case letter.
[[nodiscard]] std::string game_bucket(std::string_view normalized_name);

// Folder of one account's files, with a trailing '/'. The email must be normalized.
[[nodiscard]] std::string game_account_folder(std::string_view normalized_email);

// One file of a converted character that no account owns. extension includes its first dot.
// The game does not read this folder yet.
[[nodiscard]] std::string unclaimed_file(
    std::string_view normalized_name, std::string_view extension);

} // namespace rots::storage_fs

#endif
