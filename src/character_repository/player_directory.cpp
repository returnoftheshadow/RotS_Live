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
        if (saved_twice || rebuilt.used_by_another(saved.persistent_id, saved.name)) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }
        rebuilt.update(saved.name, saved.persistent_id, saved.level);
    }

    *this = std::move(rebuilt);
    return StoreStatus::success({ });
}

const PlayerDirectory::Entry* PlayerDirectory::find(std::string_view name) const
{
    const auto found = entries.find(normalize(name));
    if (found == entries.end()) {
        return nullptr;
    }
    return &found->second;
}

bool PlayerDirectory::used_by_another(
    domain_ids::PersistentId persistent_id, std::string_view name) const
{
    const auto found = names_by_id.find(persistent_id.value());
    return found != names_by_id.end() && found->second != normalize(name);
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

void PlayerDirectory::update(
    std::string_view name, domain_ids::PersistentId persistent_id, std::int32_t level)
{
    const auto found = entries.find(normalize(name));
    if (found == entries.end() || persistent_id.value() == 0
        || used_by_another(persistent_id, name)) {
        return;
    }

    Entry& entry = found->second;
    names_by_id.erase(entry.persistent_id.value());
    names_by_id.emplace(persistent_id.value(), entry.name);
    entry.persistent_id = persistent_id;
    entry.level = level;
}

void PlayerDirectory::rename(std::string_view name, std::string_view new_name)
{
    const Entry* const listed = find(name);
    if (listed == nullptr) {
        return;
    }

    Entry renamed = *listed;
    renamed.name = new_name;
    remove(name);
    add(renamed);
}

void PlayerDirectory::remove(std::string_view name)
{
    const auto found = entries.find(normalize(name));
    if (found == entries.end()) {
        return;
    }

    names_by_id.erase(found->second.persistent_id.value());
    entries.erase(found);
}

} // namespace rots::character_repository
