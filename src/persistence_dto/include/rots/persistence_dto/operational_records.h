#ifndef ROTS_PERSISTENCE_DTO_OPERATIONAL_RECORDS_H
#define ROTS_PERSISTENCE_DTO_OPERATIONAL_RECORDS_H

#include "rots/domain_ids/domain_ids.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rots::persistence_dto {

// One post saved on a bulletin board.
struct BoardPost {
    std::int32_t message_number = 0; // Stable post number across deletions.
    std::int64_t posted_at = 0; // Unix seconds when authored.
    std::string heading; // Displayed subject line.
    std::string body; // Authored message.
    std::int32_t level = 0; // Author level when posted.
};

// One bulletin board's posts and its post-number counter.
struct BoardRecord {
    std::uint32_t schema_version = 1; // Portable board revision.

    // Highest post number given out; kept when that post is removed.
    std::int32_t last_message = 0;

    std::vector<BoardPost> entries; // Posts in display order.
};

// One delivered letter. Names survive character deletion or renaming.
struct MailMessage {
    std::optional<domain_ids::PersistentId> sender; // Absent for unresolved historical senders.
    std::optional<domain_ids::PersistentId> recipient; // Absent until the name is resolved.
    std::string sender_name; // Original sender as displayed.
    std::string recipient_name; // Stored delivery name.
    std::int64_t sent_at = 0; // Unix seconds.
    std::string body; // Complete letter across legacy blocks.
};

// One player kill in chronological history.
struct PkillRecord {
    domain_ids::PersistentId killer { 0u }; // Credited character.
    domain_ids::PersistentId victim { 0u }; // Defeated character.
    std::int64_t occurred_at = 0; // Unix seconds.

    // Both effective levels at the time of the kill, which decide when the record expires.
    std::int32_t killer_level = 0;
    std::int32_t victim_level = 0;

    std::int32_t killer_points = 0; // Warpoints awarded to the killer.
    std::int32_t victim_points = 0; // Warpoint change for the victim, negative for a loss.
};

// One recorded crime and the players involved.
struct CrimeRecord {
    domain_ids::PersistentId offender { 0u }; // Accused character.
    std::optional<domain_ids::PersistentId> victim; // Absent for unresolved references.
    std::optional<domain_ids::PersistentId> witness; // Recorded witness when known.
    std::int32_t witness_type = 0; // Legacy code for the kind of witness.
    std::int32_t crime = 0; // Offence code.
    std::int64_t occurred_at = 0; // Unix seconds.
};

// A single site restriction.
struct BanRecord {
    std::string site; // Text matched anywhere in the connecting host name.
    std::string actor; // Staff member who recorded it.

    // 1 blocks new characters, 2 all but approved characters, 3 every connection.
    std::int32_t level = 0;

    std::int64_t created_at = 0; // Unix seconds.
};

// One saved collection of records with its schema version.
template <class Entry>
struct OperationalRecords {
    std::uint32_t schema_version = 1; // Portable collection revision.
    std::vector<Entry> entries; // In source order.
};

} // namespace rots::persistence_dto

#endif
