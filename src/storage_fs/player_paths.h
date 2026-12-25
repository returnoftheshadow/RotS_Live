#ifndef ROTS_STORAGE_FS_PLAYER_PATHS_H
#define ROTS_STORAGE_FS_PLAYER_PATHS_H
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_ports/character_key.h"
#include "rots/storage_ports/store_result.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace rots::storage_fs::detail {
// Largest player ID the legacy 32-bit signed field can hold.
inline constexpr std::uint64_t LEGACY_LIMIT = std::numeric_limits<std::int32_t>::max();
// Starts the directory of an account or vault and the file name of a character.
inline constexpr std::string_view KEY_PREFIX = "u-";
// Owner-only file that creates missing parents and fails the commit if the target exists.
inline constexpr WriteOptions PRIVATE_CREATE { FileAccess::PRIVATE, true, true };

// Return the highest player ID issued or reserved, never below LEGACY_LIMIT. NOT_FOUND before
// an import, CORRUPT_DATA if the counter is damaged, RECOVERY_REQUIRED while the root directory
// holds a reservation.
[[nodiscard]] storage_ports::StoreResult<std::uint64_t> high_water(const AtomicFileStore& files);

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

// Directory of the account with this normalized email. The prefix keeps names such as "con"
// valid on Windows. An email that starts with the prefix gets another, so removing one
// always recovers the email.
inline std::filesystem::path account_directory(std::string_view email)
{
    return std::filesystem::path("accounts") / (std::string(KEY_PREFIX) + std::string(email));
}

// Path of one file of a character. extension includes its leading dot.
inline std::filesystem::path asset(storage_ports::CharacterKey key, std::string_view extension)
{
    const std::string name = storage_keys::normalize(key.name);
    return account_directory(key.owner_email)
        / (std::string(KEY_PREFIX) + name + std::string(extension));
}

// Path of a vault file, keyed by normalized account name.
inline std::filesystem::path vault_path(std::string_view account, std::string_view file)
{
    return std::filesystem::path("vaults")
        / (std::string(KEY_PREFIX) + std::string(account)) / file;
}

// True for a normalized email and a valid character name in any letter case.
inline bool valid(storage_ports::CharacterKey key)
{
    return storage_keys::valid_email(key.owner_email)
        && storage_keys::valid_character_name(key.name);
}
} // namespace rots::storage_fs::detail

#endif
