#ifndef ROTS_CHARACTER_REPOSITORY_PLAYER_DIRECTORY_H
#define ROTS_CHARACTER_REPOSITORY_PLAYER_DIRECTORY_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/store_result.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rots::character_repository {

// Maps character names to their owners, IDs and levels, and keeps both names and IDs unique across
// all accounts. Names are looked up in any case.
class PlayerDirectory {
public:
    // One character on some account's roster.
    struct Entry {
        std::string name; // Normalized name, the directory's key.
        std::string owner_email; // Normalized email of the account that lists the name.
        domain_ids::PersistentId persistent_id { 0u }; // Zero while nothing is saved under name.
        std::int32_t level = 0; // Level when last saved.
    };

    // Replaces the contents by every name on the accounts' rosters, with the ID and level of its
    // saved character. A name or ID used twice is CONFLICT. A saved character without an ID, or
    // that the account it is filed under does not list, is CORRUPT_DATA. A failure leaves the
    // contents as they were.
    [[nodiscard]] storage_ports::StoreStatus rebuild(
        const std::vector<persistence_dto::AccountRecord>& accounts,
        const std::vector<storage_ports::CharacterStore::Summary>& saved_characters);

    // Returns the entry for name, or null. It stays valid until the directory changes.
    [[nodiscard]] const Entry* find(std::string_view name) const;
    // True when a character other than name has this ID.
    [[nodiscard]] bool used_by_another(
        domain_ids::PersistentId persistent_id, std::string_view name) const;

    // Adds a character, replacing nothing. Call only when neither its name nor its ID is in use.
    void add(const Entry& entry);
    // Records a saved ID and level. Returns false without modifying the directory if name is
    // unknown, persistent_id is zero, or persistent_id belongs to another character.
    [[nodiscard]] bool update(
        std::string_view name, domain_ids::PersistentId persistent_id, std::int32_t level);
    // Moves a listed character to new_name. Returns false without modifying the directory if name
    // is unknown or new_name is already in use by another character.
    [[nodiscard]] bool rename(std::string_view name, std::string_view new_name);
    // Removes name and its ID from the directory. Returns false when name is not listed.
    [[nodiscard]] bool remove(std::string_view name);

private:
    std::map<std::string, Entry, std::less<>> entries; // Every listed character by name.
    std::map<std::uint64_t, std::string> names_by_id; // Name of each character with an ID.
};

} // namespace rots::character_repository

#endif
