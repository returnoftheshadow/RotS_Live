#ifndef ROTS_STORAGE_FS_USED_PLAYER_IDS_H
#define ROTS_STORAGE_FS_USED_PLAYER_IDS_H

#include <cstdint>
#include <filesystem>

namespace rots::storage_fs {

// What the files under a lib show about the player IDs used so far.
struct UsedPlayerIds {
    std::uint64_t highest = 0; // Highest one that can be recorded, or 0 when there is none.
    bool too_high = false; // True when an ID above HIGHEST_PLAYER_ID is in use too.
    // False when something could hide an ID: a lib that is missing or not a folder, any problem
    // scan_player_roster() reports, a character file in an account's own folder that the account
    // record beside it does not list, an empty file in players/ whose name gives no ID, or anything in
    // archive/ but folders named by a player ID.
    bool complete = true;
};

// Finds the IDs of the characters in accounts/, players/ (deleted ones included), unclaimed/ and
// archive/. Writes nothing.
//
// At boot, call PlayerIdCounter::highest() before raise_to(), which repairs the record. Without a
// good record and a complete search, leave the record alone and create no characters until an operator
// has looked. Otherwise pass highest to raise_to(). Tell the operator when the search is not complete
// or an ID is too high.
//
// Only the counter's record knows the ID of an erased character. Some places that can show one are not
// read, and do not make the search incomplete: legacy_archive/, the players that other files refer
// to, folders in players/ and unclaimed/ that the game does not use, and a character file in a
// subfolder of an account's folder that the account's record does not name. A missing accounts/,
// players/ or unclaimed/ counts as an empty one, so a host that expects players checks for them first.
[[nodiscard]] UsedPlayerIds find_used_player_ids(const std::filesystem::path& lib);

} // namespace rots::storage_fs

#endif
