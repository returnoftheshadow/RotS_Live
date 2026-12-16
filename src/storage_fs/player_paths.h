#pragma once
#include "rots/persistence_codec/identity.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/character_key.h"
#include "rots/storage_ports/store_result.h"
#include <algorithm>
#include <filesystem>

namespace rots::storage_fs::detail {
constexpr std::uint64_t LEGACY_LIMIT = 2147483647;
// Read a complete, intact checkpoint. Never infer an allocation from missing data.
storage_ports::StoreResult<std::uint64_t> high_water(const AtomicFileStore& files);

// Preserve loader provenance even for items inside saved followers and vaults.
inline std::uint64_t largest_loader(const std::vector<persistence_dto::ObjectRecord>& objects)
{
    std::uint64_t largest = 0;
    for (const auto& object : objects) {
        largest = std::max(largest, persistence_dto::referenced_id(object.loaded_by));
    }
    return largest;
}

inline std::uint64_t largest_loader(const persistence_dto::InventoryBundleRecord& inventory)
{
    auto largest = largest_loader(inventory.objects);
    for (const auto& follower : inventory.followers) {
        largest = std::max(largest, largest_loader(follower.objects));
    }
    return largest;
}

inline std::uint64_t largest_loader(const persistence_dto::BankVaultRecord& vault)
{
    std::uint64_t largest = 0;
    for (const auto& slot : vault.slots) {
        largest = std::max(largest, largest_loader(slot.objects));
    }
    return largest;
}

// Prefix every normalized key, including existing names beginning with the prefix.
// '%' stays literal. Removing exactly one prefix is the entire inverse.
inline std::filesystem::path account_directory(std::string_view email)
{
    return std::filesystem::path("accounts") / ("u-" + std::string(email));
}
inline std::filesystem::path asset(storage_ports::CharacterKey key, std::string_view extension)
{
    return account_directory(key.owner_email) / ("u-" + persistence_codec::normalize(key.name) + std::string(extension));
}
inline std::filesystem::path vault_path(std::string_view account, std::string_view file)
{
    return std::filesystem::path("vaults") / ("u-" + std::string(account)) / file;
}
inline bool valid(storage_ports::CharacterKey key)
{
    return persistence_codec::valid_email(key.owner_email) && persistence_codec::valid_character_name(key.name);
}
} // namespace rots::storage_fs::detail
