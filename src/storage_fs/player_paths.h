#ifndef ROTS_STORAGE_FS_PLAYER_PATHS_H
#define ROTS_STORAGE_FS_PLAYER_PATHS_H
#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/storage_ports/character_key.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::storage_fs::detail {
// The record in each account's folder.
inline constexpr std::string_view ACCOUNT_FILE = "account.json";
// The vaults in each account's folder, one for each side.
inline constexpr std::string_view LIGHT_VAULT_FILE = "vault_light.json";
inline constexpr std::string_view DARK_VAULT_FILE = "vault_dark.json";
inline constexpr std::string_view THIRD_VAULT_FILE = "vault_third.json";
// Every file owned by a character, including the opaque migration backup. Without the first, the
// others are orphans.
inline constexpr std::string_view CHARACTER_ASSETS[] = {
    storage_keys::CHARACTER_SUFFIX, storage_keys::INVENTORY_SUFFIX, storage_keys::EXPLOITS_SUFFIX,
    storage_keys::MIGRATION_SUFFIX
};
// Largest player ID the server can hold, in 32 signed bits.
inline constexpr std::uint64_t LEGACY_LIMIT = std::numeric_limits<std::int32_t>::max();
// Owner-only file that creates missing parents and fails the commit if the target exists.
inline constexpr WriteOptions PRIVATE_CREATE { FileAccess::PRIVATE, true, true };

// Return the highest player ID recorded as having loaded one of these objects, or 0.
// The overloads cover an inventory with its followers' gear, and a vault's deposits.
inline std::uint64_t largest_loader(const std::vector<persistence_dto::ObjectRecord>& objects)
{
    std::uint64_t largest = 0;
    for (const persistence_dto::ObjectRecord& object : objects) {
        const std::uint64_t loader = persistence_dto::referenced_id(object.loaded_by);
        largest = std::max(largest, loader);
    }
    return largest;
}

inline std::uint64_t largest_loader(const persistence_dto::InventoryBundleRecord& inventory)
{
    std::uint64_t largest = largest_loader(inventory.objects);
    for (const persistence_dto::InventoryBundleRecord::Follower& follower : inventory.followers) {
        const std::uint64_t loader = largest_loader(follower.objects);
        largest = std::max(largest, loader);
    }
    return largest;
}

inline std::uint64_t largest_loader(const persistence_dto::BankVaultRecord& vault)
{
    std::uint64_t largest = 0;
    for (const persistence_dto::BankVaultRecord::Slot& slot : vault.slots) {
        const std::uint64_t loader = largest_loader(slot.objects);
        largest = std::max(largest, loader);
    }
    return largest;
}

// Folder the game keeps this account's files in. The email must be normalized.
inline std::filesystem::path account_directory(std::string_view email)
{
    const std::filesystem::path folder = game_account_folder(email);
    return folder.parent_path();
}

// Usual path of one file of a character. extension includes its leading dot. An account can keep
// its characters' gear elsewhere; see PlayerFiles.
inline std::filesystem::path asset(storage_ports::CharacterKey key, std::string_view extension)
{
    const std::string name = storage_keys::normalize(key.name);
    return account_directory(key.owner_email) / (name + std::string(extension));
}

// The link an account has for a character, or null when it does not have one.
// character_name must be normalized.
inline const persistence_dto::AccountRecord::Link* find_link(
    const persistence_dto::AccountRecord& account, std::string_view character_name)
{
    for (const persistence_dto::AccountRecord::Link& link : account.character_links) {
        if (link.character_name == character_name) {
            return &link;
        }
    }
    return nullptr;
}

// The gear path an account gives a character, or the usual one when it gives none. Nothing for a
// path that cannot be this character's. character_name must be normalized.
inline std::optional<std::filesystem::path> linked_gear_path(
    const persistence_dto::AccountRecord& account, std::string_view character_name)
{
    const std::string file = std::string(character_name) + storage_keys::INVENTORY_SUFFIX;
    const std::filesystem::path folder = account_directory(account.normalized_email);
    const persistence_dto::AccountRecord::Link* const link = find_link(account, character_name);
    if (link == nullptr || link->object_path.empty()) {
        return folder / file;
    }

    if (!owned_asset_path(link->object_path, file)) {
        return std::nullopt;
    }
    return folder / link->object_path;
}

// Path of one vault file of the account with this normalized email.
inline std::filesystem::path vault_path(std::string_view email, std::string_view file)
{
    return account_directory(email) / file;
}

// True for a normalized email and a valid character name in any letter case.
inline bool valid(storage_ports::CharacterKey key)
{
    return storage_keys::valid_email(key.owner_email)
        && storage_keys::valid_character_name(key.name);
}
} // namespace rots::storage_fs::detail

#endif
