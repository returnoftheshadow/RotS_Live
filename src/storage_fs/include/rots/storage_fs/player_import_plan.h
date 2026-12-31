#ifndef ROTS_STORAGE_FS_PLAYER_IMPORT_PLAN_H
#define ROTS_STORAGE_FS_PLAYER_IMPORT_PLAN_H

#include "rots/outcome/outcome.h"
#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include "rots/storage_fs/snapshot_file.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::storage_fs {

// Why one character or file was left out of an import.
enum class HoldReason {
    MISSING_PLAYER, // An account lists the character, but it has no player file.
    // The account has the character's own file, but its object file or its exploit history is gone.
    // The game writes all three together and never removes one alone.
    MISSING_INVENTORY,
    MISSING_EXPLOITS,
    // The file has something the converter does not recognise or cannot keep. The game may still
    // load it. An object file is held only when it cannot be rescued either.
    INVALID_PLAYER,
    INVALID_INVENTORY,
    INVALID_EXPLOITS,
    // More than one versioned player file, or a refused player file with the character's name.
    AMBIGUOUS_VERSION,
    NAME_CONFLICT, // The player file names another character.
    // Its player ID differs from the file name's or an older file's, or is another character's.
    ID_CONFLICT,
    POSSIBLY_OWNED, // No account lists it, but a file in an account's folder has its name.
    STRAY_FILE, // An account lists it, and an unused file in an account's folder has its name.
    // The name is reserved on some systems, or its account keeps its inventory and another
    // character's in folders whose names differ only in case. Neither can be published everywhere.
    UNPORTABLE_NAME,
    UNEXPECTED_FILE // Not a file the game would have written there.
};

// One character held out whole, or one unexpected file.
struct HeldEntry {
    // One-based snapshot position of the file at fault. For a missing one, of the account
    // (MISSING_PLAYER) or of the character's own file.
    std::size_t position = 0;
    HoldReason reason = HoldReason::INVALID_PLAYER; // First problem found.
    std::string character; // Normalized name; empty when the entry is only a file.
};

// One character published without the damaged end of its object file.
struct RescuedEntry {
    std::size_t position = 0; // One-based snapshot position of the object file.
    // This section and every later one are missing from the published inventory.
    legacy_player_codec::InventorySection first_lost = legacy_player_codec::InventorySection::FOLLOWERS;
};

// Totals of one import. staff_only, without_inventory and without_history describe characters
// that owned or unclaimed already counts.
struct PlayerImportCounts {
    std::size_t accounts = 0; // Accounts checked and copied.
    std::size_t vaults = 0; // Vault files checked and copied.
    std::size_t owned = 0; // Characters published under an account.
    std::size_t unclaimed = 0; // Characters published without an account.
    std::size_t staff_only = 0; // Unclaimed characters without a usable password.
    std::size_t without_inventory = 0; // Published characters that had no object file.
    std::size_t without_history = 0; // Published characters that had no exploit file.
    std::size_t leftovers = 0; // Older files and backups of characters found in newer ones.
    std::size_t orphans = 0; // Object and exploit files of no current character.
    std::size_t archived = 0; // Files of deleted characters and in the legacy archive.
    std::size_t unrelated = 0; // Files outside the folders the game keeps characters in.
};

// Everything one import will publish, decided before anything is written.
struct PlayerImportPlan {
    std::map<std::filesystem::path, std::string> outputs; // Complete files by destination key.
    std::vector<HeldEntry> held; // Characters and files left out, by snapshot position.
    // Characters published without part of their inventory, by snapshot position.
    std::vector<RescuedEntry> rescued;
    PlayerImportCounts counts; // Totals for the report.
};

// Why no plan could be made.
struct PlayerImportRefusal {
    // What was wrong with the snapshot.
    enum class Reason {
        DUPLICATE_KEY, // A later input repeats a path.
        INVALID_ACCOUNT, // An account record is damaged, misplaced or lists an impossible path.
        MISSING_ACCOUNT, // An account's folder has no account record, whatever else it holds.
        SHARED_ACCOUNT, // Two records claim one account name or email.
        SHARED_CHARACTER, // Two accounts, or one twice, list the same character.
        INVALID_VAULT, // A vault cannot be read without loss.
        UNPORTABLE_NAME, // An account's folder name is reserved on some systems.
        HASH_FAILED // A recovered password could not be hashed.
    };
    std::size_t position = 0; // One-based snapshot position of the file at fault.
    Reason reason = Reason::DUPLICATE_KEY; // First problem found.
};

// Returns a salted $6$ verifier for a recovered password, or nullopt when none could be made.
using ClaimHasher = std::function<std::optional<std::string>(std::string_view password)>;

// True when the import needs the contents of the snapshot file at key. It only counts the rest,
// such as deleted characters and hidden files. False for an empty folder.
[[nodiscard]] bool import_reads(std::string_view key);

// Plans the import of one complete, frozen copy of the game's player data into the folders the
// game uses. Characters no account owns go to unclaimed/ with a claim file.
//
// A damaged character is held out whole and does not stop the others. A damaged or missing
// account record refuses the plan. The snapshot must list every empty folder below accounts/ (see
// SnapshotFile::key), because an account folder that lost its files refuses the plan too. A missing
// folder cannot be noticed here, so the caller must confirm that none is.
[[nodiscard]] outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> plan_player_import(
    const std::vector<SnapshotFile>& snapshot, const ClaimHasher& hash_password);

} // namespace rots::storage_fs

#endif
