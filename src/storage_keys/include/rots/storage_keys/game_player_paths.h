#ifndef ROTS_STORAGE_KEYS_GAME_PLAYER_PATHS_H
#define ROTS_STORAGE_KEYS_GAME_PLAYER_PATHS_H

#include <string>
#include <string_view>

// Where the game keeps player data, relative to its lib directory and with '/' separators.
namespace rots::storage_keys {

// One file in the folder that root keeps for name's first letter. name must be normalized;
// extension follows it as given.
[[nodiscard]] std::string filed_path(
    std::string_view root, std::string_view name, std::string_view extension);

// Folder of one account's files, with a trailing '/'. The email must be normalized.
[[nodiscard]] std::string game_account_folder(std::string_view normalized_email);

// One file of a converted character that no account owns. extension includes its first dot.
[[nodiscard]] std::string unclaimed_file(
    std::string_view normalized_name, std::string_view extension);

// True when path, which an account gives for one of its character's files, is file or lies below
// plain subfolders of the account's folder and ends in file.
[[nodiscard]] bool owned_asset_path(std::string_view path, std::string_view file);

} // namespace rots::storage_keys

#endif
