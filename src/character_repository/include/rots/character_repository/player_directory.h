#ifndef ROTS_CHARACTER_REPOSITORY_PLAYER_DIRECTORY_H
#define ROTS_CHARACTER_REPOSITORY_PLAYER_DIRECTORY_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/character_store.h"
#include "rots/storage_ports/store_result.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rots::character_repository {

// Maps character names to their owners, IDs and levels, and knows which names and IDs are taken.
// Names are looked up in any case.
//
// The stored records can disagree about whose a character is. A name that several accounts list is
// shared: nobody can use it, so it has no entry. An ID that several characters have stops none of
// them. Only rebuild makes a name or an ID shared. An ID stops being shared as its characters go.
class PlayerDirectory {
public:
    // One character on some account's roster.
    struct Entry {
        std::string name; // Normalized name, the directory's key.
        std::string owner_email; // Normalized email of the account that lists the name.
        domain_ids::PersistentId persistent_id { 0u }; // Zero while no usable save is known.
        std::int32_t level = 0; // Level when last saved.
    };

    // Replaces the contents by every name on the accounts' rosters, with the ID and level of its
    // saved character, and by the names in reserved_names, which no new character may take. A
    // failure is a fault in the store and leaves the contents as they were: CONFLICT for a
    // character that one account lists or has saved twice, CORRUPT_DATA for a saved one without an
    // ID or that the account it is filed under does not list.
    [[nodiscard]] storage_ports::StoreStatus rebuild(
        const std::vector<persistence_dto::AccountRecord>& accounts,
        const std::vector<storage_ports::CharacterStore::Summary>& saved_characters,
        const std::vector<std::string>& reserved_names = { });

    // Returns the entry for name, or null for an unknown or shared one. It stays valid until the
    // directory changes.
    [[nodiscard]] const Entry* find(std::string_view name) const;
    // True when the account at owner_email lists name, shared or not.
    [[nodiscard]] bool listed_by(std::string_view name, std::string_view owner_email) const;
    // True when several accounts list name.
    [[nodiscard]] bool shared(std::string_view name) const;
    // True when any account lists name or it is reserved.
    [[nodiscard]] bool name_taken(std::string_view name) const;
    // True when a character of another name than this has the ID.
    [[nodiscard]] bool used_by_another(
        domain_ids::PersistentId persistent_id, std::string_view name) const;
    // Returns one entry for each account that lists a shared name, sorted by name.
    [[nodiscard]] std::vector<Entry> sharing_a_name() const;
    // Returns every character whose ID another one has too, sorted by name.
    [[nodiscard]] std::vector<Entry> sharing_an_id() const;

    // Adds a character, replacing nothing. Call only when neither its name nor its ID is in use.
    void add(const Entry& entry);
    // Records a saved ID and level. Returns false without modifying the directory if name is
    // unknown or shared, persistent_id is zero, or persistent_id is new to this character and
    // belongs to another.
    [[nodiscard]] bool update(
        std::string_view name, domain_ids::PersistentId persistent_id, std::int32_t level);
    // Moves a listed character to new_name. Returns false without modifying the directory if name
    // is unknown or shared, or new_name is another taken name.
    [[nodiscard]] bool rename(std::string_view name, std::string_view new_name);
    // Removes name and its ID from the directory. A reserved name stays reserved. Returns false
    // when name is not listed or is shared.
    [[nodiscard]] bool remove(std::string_view name);

private:
    // Every listed character by name. A shared name has one entry for each account.
    using Entries = std::multimap<std::string, Entry, std::less<>>;

    // Returns the entry of name on the account at owner_email, or the end of entries.
    [[nodiscard]] Entries::const_iterator locate(
        std::string_view name, std::string_view owner_email) const;
    // Adds entry as it is, beside any other of its name or ID.
    void insert(const Entry& entry);
    // Forgets that the character called normalized_name has this ID, if it does.
    void release_id(domain_ids::PersistentId persistent_id, const std::string& normalized_name);

    Entries entries; // Listed characters, shared names included.
    std::multimap<std::uint64_t, std::string> names_by_id; // Name of each character with an ID.
    std::set<std::string> reserved; // Normalized names in use outside the usable accounts.
};

} // namespace rots::character_repository

#endif
