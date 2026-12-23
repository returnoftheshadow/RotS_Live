#ifndef ROTS_STORAGE_KEYS_PLAYER_PATHS_H
#define ROTS_STORAGE_KEYS_PLAYER_PATHS_H

#include <array>
#include <string_view>

// Which folder and file endings the game's lib uses for a player's or account's files.
namespace rots::storage_keys {

// Holds names that do not start with a letter. In the legacy folders it also holds deleted
// characters, under any name.
inline constexpr std::string_view OTHER_FOLDER = "ZZZ";

// Every folder that player_folder returns.
inline constexpr std::array<std::string_view, 6> PLAYER_FOLDERS {
    "A-E", "F-J", "K-O", "P-T", "U-Z", OTHER_FOLDER
};

// Endings of the files an account keeps for each character, after the normalized name.
inline constexpr char CHARACTER_SUFFIX[] = ".character.json";
inline constexpr char INVENTORY_SUFFIX[] = ".objects.json";
inline constexpr char EXPLOITS_SUFFIX[] = ".exploits.json";
// A copy of the legacy files, kept when an early account took the character over.
inline constexpr char MIGRATION_SUFFIX[] = ".migration.json";

// Endings of the legacy files, after the normalized name. The legacy player file has no fixed
// ending: see player_file_name.h.
inline constexpr char LEGACY_INVENTORY_SUFFIX[] = ".obj";
inline constexpr char LEGACY_EXPLOITS_SUFFIX[] = ".exploits";

// Returns the folder that holds the files of a character name, account name or email address. Its
// first character decides, in either letter case, so a name with leading whitespace must be
// normalized first.
[[nodiscard]] std::string_view player_folder(std::string_view name);

} // namespace rots::storage_keys

#endif
