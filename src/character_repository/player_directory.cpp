#include "rots/character_repository/player_directory.h"

#include "rots/storage_keys/identity.h"

#include <algorithm>
#include <utility>

namespace rots::character_repository {
using persistence_dto::AccountRecord;
using storage_keys::normalize;
using storage_ports::StoreError;
using storage_ports::StoreStatus;

StoreStatus PlayerDirectory::rebuild(const std::vector<AccountRecord>& accounts,
    const std::vector<storage_ports::CharacterStore::Summary>& saved_characters,
    const std::vector<std::string>& reserved_names)
{
    PlayerDirectory rebuilt;
    for (const AccountRecord& account : accounts) {
        for (const std::string& name : account.characters) {
            if (rebuilt.listed_by(name, account.normalized_email)) {
                return StoreStatus::failure(StoreError::CONFLICT);
            }
            const std::string normalized_name = normalize(name);
            rebuilt.insert({ normalized_name, account.normalized_email });
        }
    }

    for (const storage_ports::CharacterStore::Summary& saved : saved_characters) {
        const auto listed = rebuilt.locate(saved.name, saved.owner_email);
        if (listed == rebuilt.entries.end() || saved.persistent_id.value() == 0) {
            return StoreStatus::failure(StoreError::CORRUPT_DATA);
        }

        Entry entry = listed->second;
        if (entry.persistent_id.value() != 0) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }
        entry.persistent_id = saved.persistent_id;
        entry.level = saved.level;
        rebuilt.entries.erase(listed);
        rebuilt.insert(entry);
    }

    for (const std::string& name : reserved_names) {
        rebuilt.reserved.insert(normalize(name));
    }

    *this = std::move(rebuilt);
    return StoreStatus::success({ });
}

const PlayerDirectory::Entry* PlayerDirectory::find(std::string_view name) const
{
    const std::string normalized_name = normalize(name);
    if (entries.count(normalized_name) != 1) {
        return nullptr;
    }
    return &entries.find(normalized_name)->second;
}

bool PlayerDirectory::listed_by(std::string_view name, std::string_view owner_email) const
{
    return locate(name, owner_email) != entries.end();
}

bool PlayerDirectory::shared(std::string_view name) const
{
    const std::string normalized_name = normalize(name);
    return entries.count(normalized_name) > 1;
}

bool PlayerDirectory::name_taken(std::string_view name) const
{
    const std::string normalized_name = normalize(name);
    return entries.count(normalized_name) > 0 || reserved.count(normalized_name) > 0;
}

bool PlayerDirectory::used_by_another(
    domain_ids::PersistentId persistent_id, std::string_view name) const
{
    const std::string normalized_name = normalize(name);
    const auto [first, last] = names_by_id.equal_range(persistent_id.value());
    return std::any_of(first, last,
        [&normalized_name](const std::pair<const std::uint64_t, std::string>& holder) -> bool {
            return holder.second != normalized_name;
        });
}

std::vector<PlayerDirectory::Entry> PlayerDirectory::sharing_a_name() const
{
    std::vector<Entry> sharers;
    for (const std::pair<const std::string, Entry>& listed : entries) {
        if (entries.count(listed.first) > 1) {
            sharers.push_back(listed.second);
        }
    }
    return sharers;
}

std::vector<PlayerDirectory::Entry> PlayerDirectory::sharing_an_id() const
{
    std::vector<Entry> sharers;
    for (const std::pair<const std::string, Entry>& listed : entries) {
        if (names_by_id.count(listed.second.persistent_id.value()) > 1) {
            sharers.push_back(listed.second);
        }
    }
    return sharers;
}

void PlayerDirectory::add(const Entry& entry)
{
    Entry added = entry;
    added.name = normalize(entry.name);
    if (entries.count(added.name) == 0) {
        insert(added);
    }
}

bool PlayerDirectory::update(
    std::string_view name, domain_ids::PersistentId persistent_id, std::int32_t level)
{
    const Entry* const listed = find(name);
    if (listed == nullptr || persistent_id.value() == 0) {
        return false;
    }

    Entry updated = *listed;
    updated.level = level;
    if (updated.persistent_id != persistent_id) {
        if (used_by_another(persistent_id, name)) {
            return false;
        }
        updated.persistent_id = persistent_id;
    }

    const bool removed = remove(name);
    if (!removed) {
        return false;
    }
    insert(updated);
    return true;
}

bool PlayerDirectory::rename(std::string_view name, std::string_view new_name)
{
    const Entry* const listed = find(name);
    if (listed == nullptr) {
        return false;
    }

    const std::string target_name = normalize(new_name);
    if (target_name != listed->name && name_taken(target_name)) {
        return false;
    }

    Entry renamed = *listed;
    renamed.name = target_name;
    const bool removed = remove(name);
    if (!removed) {
        return false;
    }

    insert(renamed);
    return true;
}

bool PlayerDirectory::remove(std::string_view name)
{
    const Entry* const listed = find(name);
    if (listed == nullptr) {
        return false;
    }

    const std::string normalized_name = listed->name;
    release_id(listed->persistent_id, normalized_name);
    entries.erase(normalized_name);
    return true;
}

PlayerDirectory::Entries::const_iterator PlayerDirectory::locate(
    std::string_view name, std::string_view owner_email) const
{
    const std::string normalized_name = normalize(name);
    const auto [first, last] = entries.equal_range(normalized_name);
    const auto listed = std::find_if(first, last,
        [owner_email](const std::pair<const std::string, Entry>& candidate) -> bool {
            return candidate.second.owner_email == owner_email;
        });
    if (listed == last) {
        return entries.end();
    }
    return listed;
}

void PlayerDirectory::insert(const Entry& entry)
{
    entries.emplace(entry.name, entry);
    if (entry.persistent_id.value() != 0) {
        names_by_id.emplace(entry.persistent_id.value(), entry.name);
    }
}

void PlayerDirectory::release_id(
    domain_ids::PersistentId persistent_id, const std::string& normalized_name)
{
    const auto [first, last] = names_by_id.equal_range(persistent_id.value());
    const auto held = std::find_if(first, last,
        [&normalized_name](const std::pair<const std::uint64_t, std::string>& holder) -> bool {
            return holder.second == normalized_name;
        });
    if (held != last) {
        names_by_id.erase(held);
    }
}

} // namespace rots::character_repository
