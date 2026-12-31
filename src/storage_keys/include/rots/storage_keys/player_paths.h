#ifndef ROTS_STORAGE_KEYS_PLAYER_PATHS_H
#define ROTS_STORAGE_KEYS_PLAYER_PATHS_H

#include <array>
#include <string_view>

// Folder buckets and filename suffixes for player and account storage files.
namespace rots::storage_keys {

// Bucket for names that do not start with an ASCII letter, and for deleted legacy characters.
inline constexpr std::string_view OTHER_FOLDER = "ZZZ";

// Every folder that player_folder returns.
inline constexpr std::array<std::string_view, 6> PLAYER_FOLDERS {
    "A-E", "F-J", "K-O", "P-T", "U-Z", OTHER_FOLDER
};

// Account-managed character file suffix appended to the normalized name.
inline constexpr char CHARACTER_SUFFIX[] = ".character.json";
// Account-managed inventory file suffix appended to the normalized name.
inline constexpr char INVENTORY_SUFFIX[] = ".objects.json";
// Account-managed exploit log file suffix appended to the normalized name.
inline constexpr char EXPLOITS_SUFFIX[] = ".exploits.json";
// Migration snapshot suffix appended to the normalized name.
inline constexpr char MIGRATION_SUFFIX[] = ".migration.json";

// Legacy inventory file suffix appended to the normalized name.
inline constexpr char LEGACY_INVENTORY_SUFFIX[] = ".obj";
// Legacy exploit log file suffix appended to the normalized name.
inline constexpr char LEGACY_EXPLOITS_SUFFIX[] = ".exploits";

// Suffix added to a character file set aside until account.json is replaced.
inline constexpr std::string_view DELETE_PENDING_SUFFIX = ".delete-pending";
// File in an account's folder recording an in-progress character rename.
inline constexpr std::string_view RENAME_RECORD_FILE = "character-rename.pending";

// Returns the bucket folder for a character name, account name, or email address based on its
// first character (ASCII case-insensitive); callers must trim leading whitespace first.
[[nodiscard]] std::string_view player_folder(std::string_view name);

} // namespace rots::storage_keys

#endif
