#include "rots/character_repository/player_directory.h"

#include "rots/storage_keys/identity.h"

#include <utility>

namespace rots::character_repository {
using persistence_dto::AccountRecord;
using storage_keys::normalize;
using storage_ports::StoreError;
using storage_ports::StoreStatus;

StoreStatus PlayerDirectory::rebuild(const std::vector<AccountRecord>& accounts,
    const std::vector<storage_ports::CharacterStore::Summary>& saved_characters)
{
    PlayerDirectory rebuilt;
    for (const AccountRecord& account : accounts) {
        for (const std::string& name : account.characters) {
            if (rebuilt.find(name) != nullptr) {
                return StoreStatus::failure(StoreError::CONFLICT);
            }
            rebuilt.add({ name, account.normalized_email });
        }
    }

    for (const storage_ports::CharacterStore::Summary& saved : saved_characters) {
        const Entry* const listed = rebuilt.find(saved.name);
        if (listed == nullptr || listed->owner_email != saved.owner_email
            || saved.persistent_id.value() == 0) {
            return StoreStatus::failure(StoreError::CORRUPT_DATA);
        }

        const bool saved_twice = listed->persistent_id.value() != 0;
        const bool used_elsewhere = rebuilt.used_by_another(saved.persistent_id, saved.name);
        if (saved_twice || used_elsewhere) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }

        const bool updated = rebuilt.update(saved.name, saved.persistent_id, saved.level);
        if (!updated) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }
    }

    *this = std::move(rebuilt);
    return StoreStatus::success({ });
}

const PlayerDirectory::Entry* PlayerDirectory::find(std::string_view name) const
{
    const std::string normalized_name = normalize(name);
    const auto found = entries.find(normalized_name);
    if (found == entries.end()) {
        return nullptr;
    }
    return &found->second;
}

bool PlayerDirectory::used_by_another(
    domain_ids::PersistentId persistent_id, std::string_view name) const
{
    const auto found = names_by_id.find(persistent_id.value());
    if (found == names_by_id.end()) {
        return false;
    }

    const std::string normalized_name = normalize(name);
    return found->second != normalized_name;
}

void PlayerDirectory::add(const Entry& entry)
{
    Entry added = entry;
    added.name = normalize(entry.name);
    const bool inserted = entries.emplace(added.name, added).second;
    if (inserted && added.persistent_id.value() != 0) {
        names_by_id.emplace(added.persistent_id.value(), added.name);
    }
}

bool PlayerDirectory::update(
    std::string_view name, domain_ids::PersistentId persistent_id, std::int32_t level)
{
    const std::string normalized_name = normalize(name);
    const auto found = entries.find(normalized_name);
    if (found == entries.end() || persistent_id.value() == 0) {
        return false;
    }

    if (used_by_another(persistent_id, name)) {
        return false;
    }

    Entry& entry = found->second;
    names_by_id.erase(entry.persistent_id.value());
    names_by_id.emplace(persistent_id.value(), entry.name);
    entry.persistent_id = persistent_id;
    entry.level = level;
    return true;
}

bool PlayerDirectory::rename(std::string_view name, std::string_view new_name)
{
    const Entry* const listed = find(name);
    if (listed == nullptr) {
        return false;
    }

    const std::string target_name = normalize(new_name);
    const auto existing = entries.find(target_name);
    if (existing != entries.end() && target_name != listed->name) {
        return false;
    }

    Entry renamed = *listed;
    renamed.name = target_name;
    const bool removed = remove(name);
    if (!removed) {
        return false;
    }

    add(renamed);
    return true;
}

bool PlayerDirectory::remove(std::string_view name)
{
    const std::string normalized_name = normalize(name);
    const auto found = entries.find(normalized_name);
    if (found == entries.end()) {
        return false;
    }

    names_by_id.erase(found->second.persistent_id.value());
    entries.erase(found);
    return true;
}

} // namespace rots::character_repository
